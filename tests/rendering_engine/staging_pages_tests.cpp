// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cstddef>
#include <optional>

#include <rendering_engine/gpu/staging_pages.hpp>

namespace gpu = rendering_engine::gpu;

TEST_CASE("staging pages: uploads follow each other, aligned, in one page")
{
    gpu::staging_pages pages{1024, 256};
    const std::optional<gpu::staging_pages::slice> first = pages.allocate(100, 0);
    REQUIRE(first.has_value());
    CHECK(first->page == 0);
    CHECK(first->offset == 0);
    CHECK(first->new_page);
    const std::optional<gpu::staging_pages::slice> second = pages.allocate(300, 0);
    REQUIRE(second.has_value());
    CHECK(second->page == 0);
    CHECK(second->offset == 256);
    CHECK_FALSE(second->new_page);
    CHECK(pages.page_count() == 1);
}

TEST_CASE("staging pages: a full page stays with its batch and another opens")
{
    gpu::staging_pages pages{1024, 256};
    REQUIRE(pages.allocate(1000, 0).has_value());
    const std::optional<gpu::staging_pages::slice> next = pages.allocate(100, 0);
    REQUIRE(next.has_value());
    CHECK(next->page == 1);
    CHECK(next->offset == 0);
    CHECK(next->new_page);
    CHECK(pages.page_count() == 2);
}

TEST_CASE("staging pages: a page is written again only once the batch that reads it has completed")
{
    gpu::staging_pages pages{1024, 256};
    REQUIRE(pages.allocate(512, 0).has_value());
    pages.close(1);

    // Batch 1 is in flight: the next upload takes a page of its own, though page 0 has room.
    const std::optional<gpu::staging_pages::slice> in_flight = pages.allocate(64, 0);
    REQUIRE(in_flight.has_value());
    CHECK(in_flight->page == 1);
    CHECK(in_flight->new_page);
    pages.close(2);

    // Batch 1 has completed, batch 2 has not: page 0 opens again from its start.
    const std::optional<gpu::staging_pages::slice> reused = pages.allocate(64, 1);
    REQUIRE(reused.has_value());
    CHECK(reused->page == 0);
    CHECK(reused->offset == 0);
    CHECK_FALSE(reused->new_page);
    CHECK(pages.page_count() == 2);
}

TEST_CASE("staging pages: a page being written is never reopened, whatever has completed")
{
    gpu::staging_pages pages{1024, 256};
    REQUIRE(pages.allocate(1000, 0).has_value());
    // Page 0 is full and pending: no batch has it, so a completed serial does not free it.
    const std::optional<gpu::staging_pages::slice> next = pages.allocate(1000, 99);
    REQUIRE(next.has_value());
    CHECK(next->page == 1);
    pages.close(5);
    const std::optional<gpu::staging_pages::slice> after = pages.allocate(10, 5);
    REQUIRE(after.has_value());
    CHECK(after->page == 0);
    CHECK(pages.page_count() == 2);
}

TEST_CASE("staging pages: an empty upload or one larger than a page has no slice")
{
    gpu::staging_pages pages{1024, 256};
    CHECK_FALSE(pages.allocate(0, 0).has_value());
    CHECK_FALSE(pages.allocate(1025, 0).has_value());
    CHECK(pages.allocate(1024, 0).has_value());
    pages.reset();
    CHECK(pages.page_count() == 0);
}
