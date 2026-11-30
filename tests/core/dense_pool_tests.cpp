// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <algorithm>
#include <string>
#include <vector>

#include <core/dense_pool.hpp>

namespace
{
    std::vector<int> values_of(const core::dense_pool<int>& pool)
    {
        return std::vector<int>{pool.values().begin(), pool.values().end()};
    }
} // namespace

TEST_CASE("dense_pool: values stay in insertion order across erases")
{
    core::dense_pool<int> pool;
    const auto a = pool.insert(1);
    const auto b = pool.insert(2);
    const auto c = pool.insert(3);
    const auto d = pool.insert(4);
    CHECK(values_of(pool) == std::vector<int>{1, 2, 3, 4});

    pool.erase(b);
    CHECK(values_of(pool) == std::vector<int>{1, 3, 4});

    // A new value goes to the end, even though it takes the freed slot.
    const auto e = pool.insert(5);
    CHECK(e.index == b.index);
    CHECK(values_of(pool) == std::vector<int>{1, 3, 4, 5});

    pool.erase(a);
    CHECK(values_of(pool) == std::vector<int>{3, 4, 5});

    // Every surviving handle still reaches its own value after the shifts.
    CHECK(*pool.get(c) == 3);
    CHECK(*pool.get(d) == 4);
    CHECK(*pool.get(e) == 5);
}

TEST_CASE("dense_pool: an erased handle is stale and its reused slot gets a new generation")
{
    core::dense_pool<std::string> pool;
    const auto first = pool.insert("first");
    pool.erase(first);
    CHECK_FALSE(pool.contains(first));
    CHECK(pool.get(first) == nullptr);
    CHECK(pool.empty());

    const auto second = pool.insert("second");
    CHECK(second.index == first.index);
    CHECK(second.generation != first.generation);
    CHECK_FALSE(pool.contains(first));
    REQUIRE(pool.get(second) != nullptr);
    CHECK(*pool.get(second) == "second");

    // A stale handle neither erases nor reaches the slot's new value.
    pool.erase(first);
    CHECK(pool.size() == 1);
    CHECK(pool.contains(second));
}

TEST_CASE("dense_pool: invalid and out-of-range handles are rejected")
{
    core::dense_pool<int> pool;
    pool.insert(1);
    CHECK_FALSE(pool.contains(core::dense_pool<int>::handle{}));
    CHECK_FALSE(pool.contains(core::dense_pool<int>::handle{50, 1}));
    CHECK(pool.get(core::dense_pool<int>::handle{50, 1}) == nullptr);
}

TEST_CASE("dense_pool: handle_at names the value at each position of values()")
{
    core::dense_pool<int> pool;
    const auto a = pool.insert(10);
    const auto b = pool.insert(20);
    const auto c = pool.insert(30);
    pool.erase(a);

    REQUIRE(pool.size() == 2);
    CHECK(pool.handle_at(0) == b);
    CHECK(pool.handle_at(1) == c);
    for (std::size_t position = 0; position < pool.size(); ++position)
    {
        CHECK(*pool.get(pool.handle_at(position)) == pool.values()[position]);
    }
}

TEST_CASE("dense_pool: a slot recycled many times keeps handing out distinct, valid handles")
{
    core::dense_pool<int> pool;
    pool.insert(-1);
    auto handle = pool.insert(0);
    std::vector<core::dense_pool<int>::handle> retired;
    bool all_valid = true;
    for (int round = 1; round <= 1000; ++round)
    {
        pool.erase(handle);
        retired.push_back(handle);
        handle = pool.insert(round);
        all_valid = all_valid && handle.valid();
    }
    CHECK(all_valid);
    CHECK(values_of(pool) == std::vector<int>{-1, 1000});
    CHECK(std::none_of(retired.begin(), retired.end(), [&](const auto& old) { return pool.contains(old); }));
}
