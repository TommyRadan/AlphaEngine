// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <initializer_list>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include <alpha/config.hpp>
#include <core/memory_tracking.hpp>
#include <core/os/os.hpp>
#include <core/vfs/archive.hpp>
#include <core/vfs/async_io.hpp>
#include <core/vfs/byte_source.hpp>
#include <core/vfs/directory_mount.hpp>
#include <core/vfs/vfs.hpp>
#include <tests/support/test_support.hpp>

namespace
{
    std::string text_of(const std::vector<std::byte>& bytes)
    {
        return {reinterpret_cast<const char*>(bytes.data()), bytes.size()};
    }

    // How long a test waits for the I/O thread before it gives up and fails; the waits are bounded so a thread that
    // never answers fails the case with a message instead of holding the run.
    constexpr std::chrono::seconds k_patience{20};

    // Polls @p condition until it holds, or until the patience is spent, serving @p io between two polls as the engine
    // does between two frames: in a build without threads nothing else does.
    template<typename Condition>
    bool wait_until(core::async_io& io, Condition condition)
    {
        const auto deadline = std::chrono::steady_clock::now() + k_patience;
        while (!condition())
        {
            if (std::chrono::steady_clock::now() >= deadline)
            {
                return false;
            }
            io.serve_pending();
            std::this_thread::sleep_for(std::chrono::milliseconds{1});
        }
        return true;
    }

    // Waits for every ticket to be ready, within the patience.
    bool wait_ready(core::async_io& io, std::initializer_list<core::io_ticket*> tickets)
    {
        return wait_until(io,
                          [&] {
                              return std::all_of(tickets.begin(),
                                                 tickets.end(),
                                                 [](const core::io_ticket* ticket) { return ticket->ready(); });
                          });
    }

    // A mount whose reads wait until the test opens a gate, so a test can
    // hold the I/O thread inside one read while it queues more.
    struct gated_mount final : core::vfs_mount
    {
        std::mutex mutex;
        std::condition_variable changed;
        bool open{false};
        bool entered{false};
        std::vector<std::string> order;

        std::string describe() const override
        {
            return "gated";
        }
        bool exists(const std::string& /*relative*/) const override
        {
            return true;
        }
        bool read(const std::string& relative, std::vector<std::byte>& out, std::string& /*error*/) const override
        {
            auto& self = const_cast<gated_mount&>(*this);
            std::unique_lock lock{self.mutex};
            self.entered = true;
            self.changed.notify_all();
            // A gate nobody opens lets the read through after the patience, so the I/O thread is not held for good.
            self.changed.wait_for(lock, k_patience, [&self] { return self.open; });
            self.order.push_back(relative);
            out.assign(relative.size(), std::byte{'x'});
            return true;
        }
        std::filesystem::path native_path(const std::string& /*relative*/) const override
        {
            return {};
        }
        std::optional<std::filesystem::file_time_type> last_write_time(const std::string& /*relative*/) const override
        {
            return std::nullopt;
        }

        bool wait_entered()
        {
            std::unique_lock lock{mutex};
            return changed.wait_for(lock, k_patience, [this] { return entered; });
        }
        void release()
        {
            std::lock_guard lock{mutex};
            open = true;
            changed.notify_all();
        }
    };
} // namespace

TEST_CASE("async io: a read finishes on the I/O thread with the file's bytes, whole or by range")
{
    const tests::temporary_directory directory;
    directory.write_file("a.txt", "abcdefgh");
    core::vfs files;
    files.mount(std::make_unique<core::directory_mount>(directory.path()));
    core::async_io io{files};

    core::io_ticket whole = io.read({.path = "a.txt"});
    core::io_ticket range = io.read({.path = "a.txt", .offset = 2, .size = 3});
    core::io_ticket tail = io.read({.path = "a.txt", .offset = 5});
    core::io_ticket missing = io.read({.path = "missing.txt"});
    REQUIRE_MESSAGE(wait_ready(io, {&whole, &range, &tail, &missing}), "the I/O thread did not finish the reads");
    CHECK(whole.status() == core::io_status::done);
    CHECK(text_of(whole.take_bytes()) == "abcdefgh");
    CHECK(whole.take_bytes().empty());
    CHECK(text_of(range.take_bytes()) == "cde");
    CHECK(text_of(tail.take_bytes()) == "fgh");
    CHECK(missing.status() == core::io_status::failed);
    CHECK_FALSE(missing.error().empty());
    CHECK(io.bytes_read() == 14);
}

TEST_CASE("async io: without an I/O thread, requests wait for serve_pending, by priority, or are served by a wait")
{
    const tests::temporary_directory directory;
    directory.write_file("a.txt", "abc");
    directory.write_file("b.txt", "defg");
    core::vfs files;
    files.mount(std::make_unique<core::directory_mount>(directory.path()));
    core::async_io io{files, false};
    CHECK_FALSE(io.threaded());

    std::vector<std::string> order;
    core::io_ticket low =
        io.read({.path = "a.txt", .priority = 0}, [&order](core::io_ticket&) { order.push_back("low"); });
    core::io_ticket high =
        io.read({.path = "b.txt", .priority = 3}, [&order](core::io_ticket&) { order.push_back("high"); });
    core::io_ticket dropped = io.read({.path = "a.txt", .priority = 9});
    CHECK(dropped.cancel());
    CHECK(io.pending() == 2);
    CHECK_FALSE(low.ready());
    CHECK_FALSE(high.ready());

    io.serve_pending();
    CHECK(io.pending() == 0);
    CHECK(order == std::vector<std::string>{"high", "low"});
    CHECK(text_of(high.take_bytes()) == "defg");
    CHECK(text_of(low.take_bytes()) == "abc");
    CHECK(io.bytes_read() == 7);

    // A wait serves the queue on the waiting thread up to its own request.
    core::io_ticket first = io.read({.path = "a.txt", .priority = 1});
    core::io_ticket waited = io.read({.path = "b.txt", .priority = 0});
    core::io_ticket later = io.read({.path = "missing.txt", .priority = 0});
    waited.wait();
    CHECK(first.ready());
    CHECK(waited.status() == core::io_status::done);
    CHECK_FALSE(later.ready());
    io.wait_idle();
    CHECK(later.status() == core::io_status::failed);
}

TEST_CASE("async io: queued reads are served by priority, then in the order they came, and a cancelled one never" *
          doctest::skip(!alpha::config::threads))
{
    core::vfs files;
    auto owned = std::make_unique<gated_mount>();
    gated_mount& gate = *owned;
    files.mount(std::move(owned));
    core::async_io io{files};

    // The first read holds the thread while the rest queue up behind it.
    core::io_ticket first = io.read({.path = "first"});
    REQUIRE_MESSAGE(gate.wait_entered(), "the I/O thread did not start the first read");
    core::io_ticket low = io.read({.path = "low", .priority = 0});
    core::io_ticket high = io.read({.path = "high", .priority = 5});
    core::io_ticket low_later = io.read({.path = "low_later", .priority = 0});
    core::io_ticket raised = io.read({.path = "raised", .priority = 0});
    core::io_ticket dropped = io.read({.path = "dropped", .priority = 9});
    raised.set_priority(7);
    CHECK(dropped.cancel());
    CHECK(dropped.status() == core::io_status::cancelled);
    CHECK(io.pending() == 4);
    CHECK_FALSE(first.cancel());

    gate.release();
    REQUIRE_MESSAGE(wait_ready(io, {&first, &low, &high, &low_later, &raised}),
                    "the I/O thread did not serve the queue");
    io.wait_idle();
    CHECK(gate.order == std::vector<std::string>{"first", "raised", "high", "low", "low_later"});
    CHECK(dropped.take_bytes().empty());
}

TEST_CASE("async io: the completion runs once a read is done, and unread bytes are charged to the io tag")
{
    const tests::temporary_directory directory;
    directory.write_file("b.bin", std::string(1000, 'b'));
    core::vfs files;
    files.mount(std::make_unique<core::directory_mount>(directory.path()));
    const std::int64_t before = core::memory::stats(core::memory::tag::io).bytes;
    std::atomic<int> completions{0};
    {
        core::async_io io{files};
        core::io_ticket ticket = io.read({.path = "b.bin"},
                                         [&completions](core::io_ticket& done)
                                         { completions += done.status() == core::io_status::done ? 1 : 0; });
        REQUIRE_MESSAGE(wait_until(io, [&completions] { return completions.load() == 1; }),
                        "the completion did not run");
        io.wait_idle();
        CHECK(completions == 1);
        CHECK(core::memory::stats(core::memory::tag::io).bytes == before + 1000);
        CHECK(ticket.take_bytes().size() == 1000);
        CHECK(core::memory::stats(core::memory::tag::io).bytes == before);
    }
}

TEST_CASE("async io: destroying the I/O thread cancels what it has not started" *
          doctest::skip(!alpha::config::threads))
{
    core::vfs files;
    auto owned = std::make_unique<gated_mount>();
    gated_mount& gate = *owned;
    files.mount(std::move(owned));
    core::io_ticket started;
    core::io_ticket queued;
    {
        core::async_io io{files};
        started = io.read({.path = "started"});
        REQUIRE_MESSAGE(gate.wait_entered(), "the I/O thread did not start the read");
        queued = io.read({.path = "queued"});
        gate.release();
    }
    CHECK(started.status() == core::io_status::done);
    CHECK((queued.status() == core::io_status::cancelled || queued.status() == core::io_status::done));
}

TEST_CASE("async io: a write creates or replaces the file on the I/O thread, and a read queued after it sees it")
{
    const tests::temporary_directory directory;
    core::vfs files;
    core::async_io io{files};
    const std::filesystem::path target = directory.path() / "nested" / "out.txt";
    const auto bytes_of = [](std::string_view text)
    {
        std::vector<std::byte> bytes(text.size());
        std::memcpy(bytes.data(), text.data(), text.size());
        return bytes;
    };

    core::io_ticket first = io.write({.path = target, .bytes = bytes_of("first")});
    core::io_ticket second = io.write({.path = target, .bytes = bytes_of("second")});
    core::io_ticket read_back = io.read({.path = target});
    REQUIRE_MESSAGE(wait_ready(io, {&read_back}), "the I/O thread did not serve the read");
    CHECK(first.status() == core::io_status::done);
    CHECK(first.is_write());
    CHECK(first.take_bytes().empty());
    CHECK(second.status() == core::io_status::done);
    CHECK_FALSE(read_back.is_write());
    CHECK(text_of(read_back.take_bytes()) == "second");
    CHECK(io.bytes_written() == 11);

    // A path under a regular file cannot be created.
    core::io_ticket blocked = io.write({.path = target / "child.txt", .bytes = bytes_of("x")});
    REQUIRE_MESSAGE(wait_ready(io, {&blocked}), "the I/O thread did not serve the write");
    CHECK(blocked.status() == core::io_status::failed);
    CHECK_FALSE(blocked.error().empty());
}

namespace
{
    // An archive's bytes that have to be fetched before they read, as the web build's over HTTP: a read of a range
    // not fetched fails, and a fetch completes when the test lands it.
    struct fetched_source final : core::byte_source
    {
        explicit fetched_source(std::vector<std::byte> bytes) : memory{std::move(bytes), "remote.apak"} {}

        std::string describe() const override
        {
            return memory.describe();
        }
        std::optional<std::uint64_t> size() const override
        {
            return memory.size();
        }
        bool
        read(std::uint64_t offset, std::uint64_t size, std::vector<std::byte>& out, std::string& error) const override
        {
            if (!ready(offset, size))
            {
                out.clear();
                error = "not fetched";
                return false;
            }
            return memory.read(offset, size, out, error);
        }
        bool ready(std::uint64_t offset, std::uint64_t size) const override
        {
            // The header and the table are always at hand; an entry once fetched.
            return offset + size <= 40 || offset >= *memory.size() - 128 || landed;
        }
        bool fetch(std::uint64_t /*offset*/, std::uint64_t /*size*/, const fetched& done) const override
        {
            ++fetches;
            pending.push_back(done);
            return true;
        }
        // Lands every fetch started so far.
        void land() const
        {
            landed = true;
            for (const fetched& done : std::exchange(pending, {}))
            {
                done(true, {});
            }
        }

        core::memory_byte_source memory;
        mutable bool landed{false};
        mutable int fetches{0};
        mutable std::vector<fetched> pending;
    };
} // namespace

TEST_CASE("async io: without an I/O thread, a read the mount fetches first waits for its bytes, or fails a wait")
{
    const tests::temporary_directory source;
    source.write_file("music/theme.ogg", std::string(1024, 'm'));
    const tests::temporary_directory output;
    std::string error;
    REQUIRE(core::write_archive_from_directory(source.path(), output.path() / "content.apak", error));
    std::vector<std::byte> bytes;
    REQUIRE(core::os::read_file(output.path() / "content.apak", bytes));
    auto remote = std::make_shared<fetched_source>(std::move(bytes));
    auto mount = std::make_shared<core::archive_mount>(remote);
    REQUIRE(mount->valid());
    core::vfs files;
    files.mount(mount);
    core::async_io io{files, false};

    core::io_ticket read = io.read({.path = "music/theme.ogg", .offset = 100, .size = 200});
    io.serve_pending();
    CHECK_FALSE(read.ready());
    CHECK(remote->fetches == 1);
    // Served again before the bytes land, it waits without fetching twice.
    io.serve_pending();
    CHECK_FALSE(read.ready());
    CHECK(remote->fetches == 1);

    remote->land();
    io.serve_pending();
    REQUIRE(read.ready());
    CHECK(read.status() == core::io_status::done);
    CHECK(read.take_bytes().size() == 200);

    // A read waited for at once while its bytes are still on their way fails, naming the file.
    remote->landed = false;
    core::io_ticket waited = io.read({.path = "music/theme.ogg"});
    waited.wait();
    REQUIRE(waited.ready());
    CHECK(waited.status() == core::io_status::failed);
    CHECK(waited.error().find("music/theme.ogg") != std::string::npos);
}
