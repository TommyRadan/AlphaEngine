// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cstdint>
#include <vector>

#include <rendering_engine/renderables/draw_state.hpp>

namespace
{
    struct bind_counts
    {
        uint32_t pipelines{0};
        uint32_t materials{0};
    };

    struct state
    {
        uint64_t pipeline_id;
        int material;
    };

    // The binds a walk over @p draws issues, with each material named by
    // an index into a local array so the tracker sees distinct addresses.
    bind_counts count_binds(const std::vector<state>& draws)
    {
        static const int materials[8]{};
        rendering_engine::draw_state_tracker tracker;
        bind_counts counts{};
        for (const state& draw : draws)
        {
            const rendering_engine::draw_state_change change =
                tracker.advance(draw.pipeline_id, &materials[draw.material]);
            counts.pipelines += change.pipeline ? 1u : 0u;
            counts.materials += change.material ? 1u : 0u;
        }
        return counts;
    }
} // namespace

TEST_CASE("draw state: only adjacent draws that share state share binds")
{
    // A, B, A on one pipeline: the walk keeps the order and rebinds the
    // material for every draw rather than grouping the two A draws.
    CHECK(count_binds({{1, 0}, {1, 1}, {1, 0}}).materials == 3);
    // A, A, B: the second A draw binds nothing.
    const bind_counts runs = count_binds({{1, 0}, {1, 0}, {1, 1}});
    CHECK(runs.pipelines == 1);
    CHECK(runs.materials == 2);
}

TEST_CASE("draw state: a pipeline change rebinds the material even when it is unchanged")
{
    rendering_engine::draw_state_tracker tracker;
    const int material = 0;
    const auto first = tracker.advance(1, &material);
    CHECK(first.pipeline);
    CHECK(first.material);

    const auto same = tracker.advance(1, &material);
    CHECK_FALSE(same.pipeline);
    CHECK_FALSE(same.material);

    const auto mirrored = tracker.advance(2, &material);
    CHECK(mirrored.pipeline);
    CHECK(mirrored.material);
}
