// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cstddef>
#include <optional>
#include <set>
#include <utility>

#include <rendering_engine/gpu/slab_allocator.hpp>

namespace gpu = rendering_engine::gpu;

TEST_CASE("slab allocator: blocks round up to their class and follow each other in its page")
{
    gpu::slab_allocator slabs{4096, 256, 1024};
    const std::optional<gpu::slab_allocator::block> first = slabs.allocate(40);
    REQUIRE(first.has_value());
    CHECK(first->size == 256);
    CHECK(first->offset == 0);
    CHECK(first->new_page);
    const std::optional<gpu::slab_allocator::block> second = slabs.allocate(256);
    REQUIRE(second.has_value());
    CHECK(second->page == first->page);
    CHECK(second->offset == 256);
    CHECK_FALSE(second->new_page);

    // Another class carves a page of its own, at offsets that are multiples of its size.
    const std::optional<gpu::slab_allocator::block> larger = slabs.allocate(600);
    REQUIRE(larger.has_value());
    CHECK(larger->size == 1024);
    CHECK(larger->page != first->page);
    CHECK(larger->offset == 0);
    CHECK(larger->new_page);
    CHECK(slabs.page_count() == 2);
}

TEST_CASE("slab allocator: a full page opens another, and a freed block is reused first")
{
    gpu::slab_allocator slabs{1024, 256, 256};
    std::set<std::pair<size_t, size_t>> placed;
    for (int index = 0; index < 4; ++index)
    {
        const std::optional<gpu::slab_allocator::block> block = slabs.allocate(100);
        REQUIRE(block.has_value());
        CHECK(placed.insert({block->page, block->offset}).second);
    }
    CHECK(slabs.page_count() == 1);
    const std::optional<gpu::slab_allocator::block> fifth = slabs.allocate(100);
    REQUIRE(fifth.has_value());
    CHECK(fifth->new_page);
    CHECK(fifth->page == 1);

    slabs.free(gpu::slab_allocator::block{0, 512, 256, false});
    const std::optional<gpu::slab_allocator::block> reused = slabs.allocate(10);
    REQUIRE(reused.has_value());
    CHECK(reused->page == 0);
    CHECK(reused->offset == 512);
    CHECK_FALSE(reused->new_page);
    CHECK(slabs.page_count() == 2);
}

TEST_CASE("slab allocator: an empty request or one above the largest block has no block")
{
    gpu::slab_allocator slabs{4096, 256, 1024};
    CHECK_FALSE(slabs.allocate(0).has_value());
    CHECK_FALSE(slabs.allocate(1025).has_value());
    CHECK(slabs.allocate(1024).has_value());
    slabs.reset();
    CHECK(slabs.page_count() == 0);
    const std::optional<gpu::slab_allocator::block> after = slabs.allocate(1);
    REQUIRE(after.has_value());
    CHECK(after->page == 0);
    CHECK(after->new_page);
}
