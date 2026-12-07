// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cstdint>
#include <optional>
#include <random>
#include <vector>

#include <rendering_engine/resources/range_allocator.hpp>

using rendering_engine::range_allocator;

TEST_CASE("range allocator: allocations are aligned, packed from the start and never overlap")
{
    range_allocator allocator(1024);
    const auto a = allocator.allocate(10);
    const auto b = allocator.allocate(24, 12);
    const auto c = allocator.allocate(32, 32);
    REQUIRE(a.has_value());
    REQUIRE(b.has_value());
    REQUIRE(c.has_value());
    CHECK(a->offset == 0);
    // 10 rounded up to the next multiple of 12.
    CHECK(b->offset == 12);
    CHECK(c->offset == 64);
    CHECK(allocator.used() == 96);
    CHECK_FALSE(allocator.allocate(0).has_value());
    CHECK_FALSE(allocator.allocate(2048).has_value());
}

TEST_CASE("range allocator: freed ranges merge with their free neighbours")
{
    range_allocator allocator(300);
    const auto a = allocator.allocate(100);
    const auto b = allocator.allocate(100);
    const auto c = allocator.allocate(100);
    REQUIRE(c.has_value());
    CHECK(allocator.largest_free() == 0);
    CHECK_FALSE(allocator.allocate(1).has_value());

    allocator.free(*a);
    allocator.free(*c);
    CHECK(allocator.free_range_count() == 2);
    CHECK(allocator.largest_free() == 100);
    allocator.free(*b);
    CHECK(allocator.free_range_count() == 1);
    CHECK(allocator.largest_free() == 300);
    CHECK(allocator.used() == 0);

    // The whole span is one range again.
    const auto whole = allocator.allocate(300);
    REQUIRE(whole.has_value());
    CHECK(whole->offset == 0);
}

TEST_CASE("range allocator: alignment padding returns with the range it preceded")
{
    range_allocator allocator(256);
    const auto a = allocator.allocate(3);
    const auto b = allocator.allocate(16, 16);
    REQUIRE(b.has_value());
    CHECK(b->offset == 16);
    allocator.free(*b);
    allocator.free(*a);
    CHECK(allocator.used() == 0);
    CHECK(allocator.free_range_count() == 1);
}

TEST_CASE("range allocator: a random sequence of allocations and frees keeps ranges disjoint")
{
    std::mt19937 rng(5);
    range_allocator allocator(1 << 16);
    std::vector<range_allocator::range> live;
    for (int step = 0; step < 4000; ++step)
    {
        if (live.empty() || rng() % 3 != 0)
        {
            const uint64_t alignments[] = {1, 4, 12, 16, 20, 32};
            const uint64_t alignment = alignments[rng() % 6];
            if (const std::optional<range_allocator::range> got = allocator.allocate(1 + rng() % 300, alignment))
            {
                CHECK(got->offset % alignment == 0);
                CHECK(got->offset + got->size <= allocator.capacity());
                for (const range_allocator::range& other : live)
                {
                    const bool disjoint =
                        got->offset + got->size <= other.offset || other.offset + other.size <= got->offset;
                    REQUIRE(disjoint);
                }
                live.push_back(*got);
            }
        }
        else
        {
            const std::size_t pick = rng() % live.size();
            allocator.free(live[pick]);
            live[pick] = live.back();
            live.pop_back();
        }
    }
    for (const range_allocator::range& range : live)
    {
        allocator.free(range);
    }
    CHECK(allocator.used() == 0);
    CHECK(allocator.free_range_count() == 1);
    CHECK(allocator.largest_free() == allocator.capacity());
}

TEST_CASE("range allocator: growing keeps every range and frees the new bytes")
{
    rendering_engine::range_allocator allocator(100);
    const auto first = allocator.allocate(60);
    const auto second = allocator.allocate(30);
    REQUIRE(first.has_value());
    REQUIRE(second.has_value());
    CHECK_FALSE(allocator.allocate(20).has_value());

    // The 10 free bytes at the end merge with the new ones.
    allocator.grow(150);
    CHECK(allocator.capacity() == 150);
    CHECK(allocator.free_range_count() == 1);
    CHECK(allocator.largest_free() == 60);
    const auto third = allocator.allocate(60);
    REQUIRE(third.has_value());
    CHECK(third->offset == 90);

    // A full span grows by a free range of its own.
    allocator.grow(200);
    CHECK(allocator.largest_free() == 50);
    allocator.grow(120);
    CHECK(allocator.capacity() == 200);
    allocator.free(*first);
    allocator.free(*second);
    allocator.free(*third);
    CHECK(allocator.used() == 0);
    CHECK(allocator.free_range_count() == 1);
    CHECK(allocator.largest_free() == 200);
}
