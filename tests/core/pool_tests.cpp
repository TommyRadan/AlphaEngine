// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <algorithm>
#include <memory>
#include <string>
#include <type_traits>
#include <vector>

#include <core/pool.hpp>

namespace
{
    // Counts how many instances are alive, so a test can tell exactly when the pool constructs and destroys.
    struct tracked
    {
        explicit tracked(int value, int& live) : m_value{value}, m_live{&live}
        {
            ++*m_live;
        }

        tracked(tracked&& other) noexcept : m_value{other.m_value}, m_live{other.m_live}
        {
            ++*m_live;
        }

        tracked(const tracked&) = delete;
        tracked& operator=(const tracked&) = delete;
        tracked& operator=(tracked&&) = delete;

        ~tracked()
        {
            --*m_live;
        }

        int m_value;
        int* m_live;
    };

    struct other_tag
    {
    };
} // namespace

TEST_CASE("pool: a default-constructed handle names nothing")
{
    core::pool<int> pool;
    const core::pool<int>::handle none{};
    CHECK_FALSE(none.valid());
    CHECK_FALSE(pool.contains(none));
    CHECK(pool.get(none) == nullptr);

    const auto inserted = pool.insert(7);
    CHECK(inserted.valid());
    CHECK_FALSE(pool.contains(none));
}

TEST_CASE("pool: insert, get and erase")
{
    core::pool<std::string> pool;
    CHECK(pool.empty());

    const auto a = pool.insert(std::string{"a"});
    const auto b = pool.insert(std::string{"b"});
    REQUIRE(pool.size() == 2);
    REQUIRE(pool.get(a) != nullptr);
    REQUIRE(pool.get(b) != nullptr);
    CHECK(*pool.get(a) == "a");
    CHECK(*pool.get(b) == "b");
    CHECK(a != b);

    pool.erase(a);
    CHECK(pool.size() == 1);
    CHECK_FALSE(pool.contains(a));
    CHECK(pool.get(a) == nullptr);
    CHECK(*pool.get(b) == "b");

    // Erasing a stale handle is a no-op.
    pool.erase(a);
    CHECK(pool.size() == 1);
}

TEST_CASE("pool: a freed slot is reused with a new generation and the old handle stays stale")
{
    core::pool<int> pool;
    const auto first = pool.insert(1);
    pool.insert(2);
    pool.erase(first);

    const auto reused = pool.insert(3);
    CHECK(reused.index == first.index);
    CHECK(reused.generation != first.generation);
    CHECK(reused.valid());

    CHECK_FALSE(pool.contains(first));
    CHECK(pool.get(first) == nullptr);
    REQUIRE(pool.get(reused) != nullptr);
    CHECK(*pool.get(reused) == 3);

    // The stale handle cannot erase the value that now lives in its slot.
    pool.erase(first);
    CHECK(pool.contains(reused));
    CHECK(pool.size() == 2);
}

TEST_CASE("pool: a slot recycled many times keeps handing out distinct, valid handles")
{
    core::pool<int> pool;
    auto handle = pool.insert(0);
    const uint32_t index = handle.index;
    std::vector<core::pool<int>::handle> retired;
    bool same_slot = true;
    bool all_valid = true;
    for (int round = 1; round <= 1000; ++round)
    {
        pool.erase(handle);
        retired.push_back(handle);
        handle = pool.insert(round);
        same_slot = same_slot && handle.index == index;
        all_valid = all_valid && handle.valid();
    }
    CHECK(same_slot);
    CHECK(all_valid);
    CHECK(*pool.get(handle) == 1000);
    CHECK(std::none_of(retired.begin(), retired.end(), [&](const auto& old) { return pool.contains(old); }));
}

TEST_CASE("pool: a handle with an out-of-range index is rejected")
{
    core::pool<int> pool;
    pool.insert(1);
    const core::pool<int>::handle far{100, 1};
    CHECK_FALSE(pool.contains(far));
    CHECK(pool.get(far) == nullptr);
    pool.erase(far);
    CHECK(pool.size() == 1);
}

TEST_CASE("pool: values are constructed by insert and destroyed by erase or the pool, exactly once")
{
    int live = 0;
    {
        core::pool<tracked> pool;
        const auto a = pool.insert(tracked{1, live});
        const auto b = pool.insert(tracked{2, live});
        pool.insert(tracked{3, live});
        // The temporaries, and the husks a growing storage leaves behind, are gone again: only the three
        // stored values are alive.
        CHECK(live == 3);

        pool.erase(a);
        CHECK(live == 2);
        pool.erase(a);
        CHECK(live == 2);

        REQUIRE(pool.get(b) != nullptr);
        CHECK(pool.get(b)->m_value == 2);
    }
    CHECK(live == 0);
}

TEST_CASE("pool: iteration visits live values in slot order and skips freed slots")
{
    core::pool<int> pool;
    const auto a = pool.insert(10);
    const auto b = pool.insert(20);
    const auto c = pool.insert(30);
    pool.erase(b);

    std::vector<int> seen;
    for (int value : pool)
    {
        seen.push_back(value);
    }
    CHECK(seen == std::vector<int>{10, 30});

    std::vector<int> visited;
    pool.for_each([&](int value) { visited.push_back(value); });
    CHECK(visited == seen);

    // An iterator's handle names the slot it stands on.
    auto it = pool.begin();
    CHECK(it.handle() == a);
    ++it;
    CHECK(it.handle() == c);
    ++it;
    CHECK(it == pool.end());

    // The freed slot is reused first, so the walk is slot order, not insertion order.
    pool.insert(40);
    seen.clear();
    for (int value : pool)
    {
        seen.push_back(value);
    }
    CHECK(seen == std::vector<int>{10, 40, 30});
}

TEST_CASE("pool: handles of pools with different tags are different types")
{
    using int_handle = core::pool<int>::handle;
    using tagged_handle = core::pool<int, other_tag>::handle;
    CHECK_FALSE(std::is_same_v<int_handle, tagged_handle>);
    CHECK_FALSE(std::is_convertible_v<int_handle, tagged_handle>);
}

TEST_CASE("pool: holds move-only values")
{
    core::pool<std::unique_ptr<int>> pool;
    const auto handle = pool.insert(std::make_unique<int>(5));
    for (int i = 0; i < 64; ++i)
    {
        pool.insert(std::make_unique<int>(i));
    }
    REQUIRE(pool.get(handle) != nullptr);
    CHECK(**pool.get(handle) == 5);
}

TEST_CASE("pool: a live value stays at its address however much the pool grows")
{
    core::pool<std::string> pool;
    const auto first = pool.insert(std::string{"first"});
    const std::string* address = pool.get(first);
    REQUIRE(address != nullptr);

    std::vector<core::pool<std::string>::handle> handles;
    handles.reserve(5000);
    for (int i = 0; i < 5000; ++i)
    {
        handles.push_back(pool.insert(std::to_string(i)));
    }
    CHECK(pool.get(first) == address);
    CHECK(*address == "first");
    CHECK(pool.size() == 5001);
    CHECK(*pool.get(handles.back()) == "4999");
}

TEST_CASE("pool: an iteration goes on into values inserted ahead of it and stops at the end it was given")
{
    core::pool<int> pool;
    pool.insert(0);
    pool.insert(1);

    // Inserting while walking moves nothing the walk has reached or is about to reach.
    std::vector<int> seen;
    const auto end = pool.end();
    for (auto it = pool.begin(); it != end; ++it)
    {
        seen.push_back(*it);
        if (*it == 0)
        {
            pool.insert(2);
        }
    }
    CHECK(seen == std::vector<int>{0, 1});

    seen.clear();
    for (auto it = pool.begin(); it != pool.end(); ++it)
    {
        seen.push_back(*it);
        if (*it == 1)
        {
            pool.insert(3);
        }
    }
    CHECK(seen == std::vector<int>{0, 1, 2, 3});
}
