// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

#include <core/memory_tracking.hpp>
#include <core/vfs/async_io.hpp>
#include <core/vfs/directory_mount.hpp>
#include <core/vfs/vfs.hpp>
#include <tests/support/test_support.hpp>

namespace
{
    std::string text_of(const std::vector<std::byte>& bytes)
    {
        return {reinterpret_cast<const char*>(bytes.data()), bytes.size()};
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
            self.changed.wait(lock, [&self] { return self.open; });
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

        void wait_entered()
        {
            std::unique_lock lock{mutex};
            changed.wait(lock, [this] { return entered; });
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
    for (core::io_ticket* ticket : {&whole, &range, &tail, &missing})
    {
        ticket->wait();
        CHECK(ticket->ready());
    }
    CHECK(whole.status() == core::io_status::done);
    CHECK(text_of(whole.take_bytes()) == "abcdefgh");
    CHECK(whole.take_bytes().empty());
    CHECK(text_of(range.take_bytes()) == "cde");
    CHECK(text_of(tail.take_bytes()) == "fgh");
    CHECK(missing.status() == core::io_status::failed);
    CHECK_FALSE(missing.error().empty());
    CHECK(io.bytes_read() == 14);
}

TEST_CASE("async io: queued reads are served by priority, then in the order they came, and a cancelled one never")
{
    core::vfs files;
    auto owned = std::make_unique<gated_mount>();
    gated_mount& gate = *owned;
    files.mount(std::move(owned));
    core::async_io io{files};

    // The first read holds the thread while the rest queue up behind it.
    core::io_ticket first = io.read({.path = "first"});
    gate.wait_entered();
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
        io.wait_idle();
        CHECK(completions == 1);
        CHECK(core::memory::stats(core::memory::tag::io).bytes == before + 1000);
        CHECK(ticket.take_bytes().size() == 1000);
        CHECK(core::memory::stats(core::memory::tag::io).bytes == before);
    }
}

TEST_CASE("async io: destroying the I/O thread cancels what it has not started")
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
        gate.wait_entered();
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
    read_back.wait();
    CHECK(first.status() == core::io_status::done);
    CHECK(first.is_write());
    CHECK(first.take_bytes().empty());
    CHECK(second.status() == core::io_status::done);
    CHECK_FALSE(read_back.is_write());
    CHECK(text_of(read_back.take_bytes()) == "second");
    CHECK(io.bytes_written() == 11);

    // A path under a regular file cannot be created.
    core::io_ticket blocked = io.write({.path = target / "child.txt", .bytes = bytes_of("x")});
    blocked.wait();
    CHECK(blocked.status() == core::io_status::failed);
    CHECK_FALSE(blocked.error().empty());
}
