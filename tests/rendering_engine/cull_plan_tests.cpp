// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <algorithm>
#include <bit>
#include <cstdint>
#include <vector>

#include <core/math/aabb.hpp>
#include <core/math/vec3.hpp>
#include <rendering_engine/passes/cull_plan.hpp>

namespace
{
    namespace math = core::math;
    using rendering_engine::cull_candidate;
    using rendering_engine::cull_plan;
    using rendering_engine::cull_segment;

    cull_candidate eligible(uint64_t pipeline, uint32_t draw_index)
    {
        cull_candidate candidate{};
        candidate.key = {pipeline, 7, 0, 0, 0, 0};
        candidate.eligible = true;
        candidate.bounds = math::aabb{math::vec3{static_cast<float>(draw_index), 0.0f, 0.0f},
                                      math::vec3{static_cast<float>(draw_index) + 1.0f, 1.0f, 1.0f}};
        candidate.index_count = 36;
        candidate.first_index = draw_index * 36;
        candidate.base_vertex = static_cast<int32_t>(draw_index) * 24;
        candidate.draw_index = draw_index;
        return candidate;
    }

    cull_candidate direct()
    {
        return cull_candidate{};
    }
} // namespace

TEST_CASE("cull plan: runs of eligible draws with one key become batches, in the pass's order")
{
    // A A B direct B B A: the direct draw splits the B run, and the last A
    // starts a batch of its own, so the walk keeps the order.
    const std::vector<cull_candidate> candidates{
        eligible(1, 10), eligible(1, 11), eligible(2, 12), direct(), eligible(2, 13), eligible(2, 14), eligible(1, 15)};
    cull_plan plan;
    const std::size_t walk = plan.add_view(candidates, 0);

    const std::vector<cull_segment> expected{{true, 0}, {true, 1}, {false, 3}, {true, 2}, {true, 3}};
    const auto segments = plan.segments(walk);
    CHECK(std::vector<cull_segment>(segments.begin(), segments.end()) == expected);

    REQUIRE(plan.batches().size() == 4);
    CHECK(plan.batches()[0].first_member == 0);
    CHECK(plan.batches()[0].member_count == 2);
    CHECK(plan.batches()[1].member_count == 1);
    CHECK(plan.batches()[2].first_member == 3);
    CHECK(plan.batches()[2].member_count == 2);
    CHECK(plan.batches()[3].first_record == 5);
    CHECK(plan.record_count() == 6);
    CHECK(plan.batch_candidate(2) == 4);

    REQUIRE(plan.members().size() == 6);
    CHECK(plan.members()[3].draw_index == 13);
    CHECK(plan.members()[3].first_index == 13 * 36);
    CHECK(plan.members()[3].base_vertex == 13 * 24);
    CHECK(plan.members()[3].bounds_max.x == 14.0f);
}

TEST_CASE("cull plan: every view's batches share the member and record buffers")
{
    cull_plan plan;
    const std::vector<cull_candidate> first{eligible(1, 0), eligible(1, 1)};
    const std::vector<cull_candidate> second{eligible(1, 2), direct(), eligible(1, 3)};
    const std::size_t a = plan.add_view(first, 0);
    const std::size_t b = plan.add_view(second, 5);

    CHECK(plan.segments(a).size() == 1);
    REQUIRE(plan.segments(b).size() == 3);
    // The second view's first batch does not continue the first view's.
    CHECK(plan.segments(b)[0] == cull_segment{true, 1});
    REQUIRE(plan.batches().size() == 3);
    CHECK(plan.batches()[1].view == 5);
    CHECK(plan.batches()[1].first_member == 2);
    CHECK(plan.batches()[2].first_record == 3);
    CHECK(std::bit_cast<uint32_t>(plan.members()[2].bounds_min.w) == 5u);
    CHECK(std::bit_cast<uint32_t>(plan.members()[0].bounds_min.w) == 0u);

    plan.clear();
    CHECK(plan.members().empty());
    CHECK(plan.record_count() == 0);
}

TEST_CASE("cull plan: a draw with clusters takes a record slot per cluster")
{
    cull_candidate clustered = eligible(1, 1);
    clustered.cluster_count = 5;
    clustered.first_cluster = 40;
    clustered.cone_cull = true;
    clustered.world = math::mat4{2.0f};
    clustered.world.m[12] = 3.0f;
    clustered.world.m[13] = 4.0f;
    clustered.world_scale = 2.0f;
    const std::vector<cull_candidate> candidates{eligible(1, 0), clustered, eligible(1, 2), eligible(2, 3)};
    cull_plan plan;
    plan.add_view(candidates, 0);

    REQUIRE(plan.batches().size() == 2);
    CHECK(plan.batches()[0].member_count == 3);
    CHECK(plan.batches()[0].record_count == 7);
    CHECK(plan.batches()[1].first_record == 7);
    CHECK(plan.batches()[1].record_count == 1);
    CHECK(plan.record_count() == 8);

    REQUIRE(plan.members().size() == 4);
    const auto slot = [&plan](std::size_t member)
    { return std::bit_cast<uint32_t>(plan.members()[member].bounds_max.w); };
    CHECK(slot(0) == 0u);
    CHECK(slot(1) == 1u);
    CHECK(slot(2) == 6u);
    CHECK(slot(3) == 7u);
    const auto& member = plan.members()[1];
    CHECK(member.first_cluster == 40);
    CHECK(member.cluster_count == 5);
    CHECK(member.cluster_flags == rendering_engine::cull_cluster_flags::cone);
    CHECK(member.error_scale == 2.0f);
    CHECK(member.world_rows[0].x == 2.0f);
    CHECK(member.world_rows[0].w == 3.0f);
    CHECK(member.world_rows[1].w == 4.0f);
    CHECK(member.world_rows[2].z == 2.0f);
    CHECK(plan.members()[0].cluster_count == 0);
}

TEST_CASE("cull plan: each record slot names the draw of the member it belongs to")
{
    cull_candidate clustered = eligible(1, 1);
    clustered.cluster_count = 3;
    const std::vector<cull_candidate> candidates{eligible(1, 0), clustered, eligible(1, 2), eligible(2, 3)};
    cull_plan plan;
    plan.add_view(candidates, 0);
    plan.add_view(candidates, 1);

    std::vector<uint32_t> slots{99u};
    rendering_engine::cull_slot_draw_indices(plan.members(), slots);

    const std::vector<uint32_t> expected{0u, 1u, 1u, 1u, 2u, 3u, 0u, 1u, 1u, 1u, 2u, 3u};
    CHECK(slots == expected);
    REQUIRE(slots.size() == plan.record_count());
    for (const auto& member : plan.members())
    {
        const uint32_t first = std::bit_cast<uint32_t>(member.bounds_max.w);
        const uint32_t count = std::max(member.cluster_count, 1u);
        for (uint32_t slot = first; slot < first + count; ++slot)
        {
            CHECK(slots[slot] == member.draw_index);
        }
    }
}
