// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <thread>
#include <vector>

#include <alpha/config.hpp>
#include <core/job_pool.hpp>

TEST_CASE("job_pool: starts one worker per hardware thread besides the caller, within the thread limit, and none in "
          "a build without threads")
{
    core::job_pool pool;
    const unsigned int hardware = std::max(std::thread::hardware_concurrency(), 1u);
    unsigned int expected = alpha::config::threads ? hardware - 1 : 0u;
    if constexpr (alpha::config::thread_limit > 0)
    {
        // One thread of the limit is the I/O thread's.
        expected = std::min(expected, alpha::config::thread_limit - 1);
    }
    CHECK(pool.worker_count() == expected);
}

TEST_CASE("job_pool: parallel_for runs every index exactly once")
{
    core::job_pool pool;
    constexpr std::size_t k_count = 10000;
    std::vector<std::atomic<int>> visits(k_count);
    pool.parallel_for(k_count, [&](std::size_t i) { visits[i].fetch_add(1, std::memory_order_relaxed); }, 16);
    for (const std::atomic<int>& count : visits)
    {
        CHECK(count.load() == 1);
    }
}

TEST_CASE("job_pool: wait_idle returns once every dispatched job has run, at either priority")
{
    core::job_pool pool;
    std::atomic<int> runs{0};
    for (int i = 0; i < 500; ++i)
    {
        pool.dispatch([&] { runs.fetch_add(1, std::memory_order_relaxed); },
                      i % 2 == 0 ? core::job_pool::priority::low : core::job_pool::priority::high);
    }
    pool.wait_idle();
    CHECK(runs.load() == 500);
}

TEST_CASE("job_pool: a throwing job is contained and the rest still run")
{
    core::job_pool pool;
    std::atomic<int> runs{0};
    pool.parallel_for(
        256,
        [&](std::size_t i)
        {
            if (i == 3)
            {
                throw 1;
            }
            runs.fetch_add(1, std::memory_order_relaxed);
        },
        1);
    pool.dispatch([] { throw 2; });
    pool.dispatch([&] { runs.fetch_add(1, std::memory_order_relaxed); });
    pool.wait_idle();
    CHECK(runs.load() == 256);
}
