// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <vector>

#include <rendering_engine/passes/transient_aliasing.hpp>

using rendering_engine::alias_plan;
using rendering_engine::alias_request;
using rendering_engine::plan_aliasing;

namespace
{
    constexpr uint32_t k_device_local = 0b01;
    constexpr uint32_t k_host_visible = 0b10;

    alias_request request(size_t first, size_t last, uint64_t size, uint64_t alignment = 256)
    {
        return alias_request{first, last, size, alignment, k_device_local};
    }

    // Whether two placed requests of @p plan share any byte of one heap.
    bool share_memory(const alias_plan& plan, const std::vector<alias_request>& requests, size_t a, size_t b)
    {
        const auto& pa = plan.placements[a];
        const auto& pb = plan.placements[b];
        return pa.heap == pb.heap && pa.offset < pb.offset + requests[b].size &&
               pb.offset < pa.offset + requests[a].size;
    }
} // namespace

TEST_CASE("transient aliasing: resources whose lifetimes do not overlap share memory")
{
    const std::vector<alias_request> requests{request(0, 1, 4096), request(2, 3, 4096)};
    const alias_plan plan = plan_aliasing(requests);
    REQUIRE(plan.heaps.size() == 1);
    CHECK(plan.heaps[0].size == 4096);
    CHECK(plan.total_size() == 4096);
    CHECK(share_memory(plan, requests, 0, 1));
}

TEST_CASE("transient aliasing: resources alive in the same pass never overlap in memory")
{
    // The second starts in the pass the first ends in.
    const std::vector<alias_request> requests{request(0, 2, 4096), request(2, 4, 1024), request(1, 1, 512)};
    const alias_plan plan = plan_aliasing(requests);
    REQUIRE(plan.heaps.size() == 1);
    CHECK_FALSE(share_memory(plan, requests, 0, 1));
    CHECK_FALSE(share_memory(plan, requests, 0, 2));
    // The last two are never alive together.
    CHECK(share_memory(plan, requests, 1, 2));
    CHECK(plan.heaps[0].size == 4096 + 1024);
}

TEST_CASE("transient aliasing: an offset respects the resource's alignment")
{
    const std::vector<alias_request> requests{request(0, 3, 1000, 1), request(0, 3, 512, 4096)};
    const alias_plan plan = plan_aliasing(requests);
    REQUIRE(plan.heaps.size() == 1);
    CHECK(plan.placements[0].offset == 0);
    CHECK(plan.placements[1].offset == 4096);
    CHECK(plan.heaps[0].alignment == 4096);
    CHECK(plan.heaps[0].size == 4096 + 512);
}

TEST_CASE("transient aliasing: a smaller resource fills a gap a short-lived one leaves")
{
    const std::vector<alias_request> requests{
        request(0, 5, 2048),
        request(0, 1, 4096),
        request(3, 5, 1024),
    };
    const alias_plan plan = plan_aliasing(requests);
    REQUIRE(plan.heaps.size() == 1);
    CHECK(plan.placements[1].offset == 0);
    CHECK(plan.placements[0].offset == 4096);
    CHECK(plan.placements[2].offset == 0);
    CHECK(plan.total_size() == 4096 + 2048);
}

TEST_CASE("transient aliasing: resources of incompatible memory types get heaps of their own")
{
    std::vector<alias_request> requests{request(0, 1, 4096), request(2, 3, 4096)};
    requests[1].memory_type_bits = k_host_visible;
    const alias_plan plan = plan_aliasing(requests);
    REQUIRE(plan.heaps.size() == 2);
    CHECK(plan.placements[0].heap != plan.placements[1].heap);
    CHECK(plan.heaps[0].memory_type_bits == k_device_local);
    CHECK(plan.heaps[1].memory_type_bits == k_host_visible);
}

TEST_CASE("transient aliasing: equal inputs give equal plans and no request means no heap")
{
    const std::vector<alias_request> requests{request(0, 2, 300), request(1, 3, 300), request(3, 4, 300)};
    const alias_plan a = plan_aliasing(requests);
    const alias_plan b = plan_aliasing(requests);
    REQUIRE(a.placements.size() == b.placements.size());
    for (size_t i = 0; i < a.placements.size(); ++i)
    {
        CHECK(a.placements[i].heap == b.placements[i].heap);
        CHECK(a.placements[i].offset == b.placements[i].offset);
    }
    CHECK(plan_aliasing({}).heaps.empty());
}
