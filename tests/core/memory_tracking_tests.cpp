// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cstddef>
#include <cstdint>
#include <thread>
#include <utility>
#include <vector>

#include <alpha/config.hpp>
#include <core/memory_tracking.hpp>

namespace
{
    std::int64_t live_bytes(core::memory::tag tag)
    {
        return core::memory::stats(tag).bytes;
    }
} // namespace

TEST_CASE("memory tracking: an allocation is charged to its tag until it is freed")
{
    using core::memory::tag;
    const core::memory::tag_stats before = core::memory::stats(tag::other);
    core::memory::record_allocation(tag::other, 1000);
    CHECK(live_bytes(tag::other) == before.bytes + 1000);
    CHECK(core::memory::stats(tag::other).allocations == before.allocations + 1);
    CHECK(core::memory::stats(tag::other).peak_bytes >= before.bytes + 1000);
    core::memory::record_resize(tag::other, 1000, 250);
    CHECK(live_bytes(tag::other) == before.bytes + 250);
    core::memory::record_free(tag::other, 250);
    CHECK(live_bytes(tag::other) == before.bytes);
    CHECK(core::memory::stats(tag::other).allocations == before.allocations);
}

TEST_CASE("memory tracking: the peak holds the most bytes live at once until it is reset")
{
    using core::memory::tag;
    core::memory::reset_peaks();
    const std::int64_t base = live_bytes(tag::other);
    core::memory::record_allocation(tag::other, 4096);
    core::memory::record_free(tag::other, 4096);
    CHECK(core::memory::stats(tag::other).peak_bytes == base + 4096);
    core::memory::reset_peaks();
    CHECK(core::memory::stats(tag::other).peak_bytes == base);
}

TEST_CASE("memory tracking: a container on the tracking allocator charges its capacity to its tag")
{
    using core::memory::tag;
    const std::int64_t before = live_bytes(tag::other);
    {
        std::vector<std::uint32_t, core::memory::tracking_allocator<std::uint32_t, tag::other>> values;
        // A checked standard library may allocate bookkeeping of its own
        // through the allocator when the container is built, so the
        // storage is measured from there.
        const std::int64_t empty = live_bytes(tag::other);
        values.reserve(100);
        CHECK(live_bytes(tag::other) == empty + static_cast<std::int64_t>(values.capacity() * sizeof(std::uint32_t)));
        values.resize(1000);
        CHECK(live_bytes(tag::other) == empty + static_cast<std::int64_t>(values.capacity() * sizeof(std::uint32_t)));
    }
    CHECK(live_bytes(tag::other) == before);
}

TEST_CASE("memory tracking: a tracked block charges its bytes while it lives and moves its charge with it")
{
    using core::memory::tag;
    const std::int64_t before = live_bytes(tag::audio);
    {
        core::memory::tracked_block block{tag::audio, 512};
        CHECK(live_bytes(tag::audio) == before + 512);
        core::memory::tracked_block moved{std::move(block)};
        CHECK(live_bytes(tag::audio) == before + 512);
        CHECK(moved.bytes() == 512);
        moved = core::memory::tracked_block{tag::audio, 64};
        CHECK(live_bytes(tag::audio) == before + 64);
    }
    CHECK(live_bytes(tag::audio) == before);
}

TEST_CASE("memory tracking: counters stay exact under allocations from several threads" *
          doctest::skip(!alpha::config::threads))
{
    using core::memory::tag;
    const std::int64_t before = live_bytes(tag::other);
    std::vector<std::thread> threads;
    for (int t = 0; t < 4; ++t)
    {
        threads.emplace_back(
            []
            {
                for (int i = 0; i < 10000; ++i)
                {
                    core::memory::record_allocation(tag::other, 16);
                    core::memory::record_free(tag::other, 16);
                }
                core::memory::record_allocation(tag::other, 8);
            });
    }
    for (std::thread& thread : threads)
    {
        thread.join();
    }
    CHECK(live_bytes(tag::other) == before + 32);
    for (int t = 0; t < 4; ++t)
    {
        core::memory::record_free(tag::other, 8);
    }
    CHECK(live_bytes(tag::other) == before);
}
