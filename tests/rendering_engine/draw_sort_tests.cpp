// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cstdint>
#include <vector>

#include <rendering_engine/renderables/draw_item.hpp>
#include <rendering_engine/renderables/draw_state.hpp>

using rendering_engine::draw_sort_entry;
using rendering_engine::make_sort_key;
using rendering_engine::render_queue;

namespace
{
    // The indices of @p entries after sorting them, in draw order.
    std::vector<uint32_t> sorted_indices(std::vector<draw_sort_entry> entries)
    {
        rendering_engine::sort_draw_entries(entries);
        std::vector<uint32_t> indices;
        indices.reserve(entries.size());
        for (const draw_sort_entry& entry : entries)
        {
            indices.push_back(entry.index);
        }
        return indices;
    }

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

TEST_CASE("draw sort: the opaque queue groups by pipeline before depth")
{
    const uint64_t far_first_pipeline = make_sort_key(render_queue::opaque, 500.0f, 1, 0);
    const uint64_t near_second_pipeline = make_sort_key(render_queue::opaque, 1.0f, 2, 0);
    CHECK(far_first_pipeline < near_second_pipeline);
}

TEST_CASE("draw sort: the opaque queue groups by material within a pipeline before depth")
{
    const uint64_t far_first_material = make_sort_key(render_queue::opaque, 500.0f, 3, 0);
    const uint64_t near_second_material = make_sort_key(render_queue::opaque, 1.0f, 3, 1);
    CHECK(far_first_material < near_second_material);
}

TEST_CASE("draw sort: opaque draws sharing state sort front to back by depth bucket")
{
    const uint64_t near_key = make_sort_key(render_queue::opaque, 1.0f, 3, 2);
    const uint64_t middle_key = make_sort_key(render_queue::opaque, 10.0f, 3, 2);
    const uint64_t far_key = make_sort_key(render_queue::opaque, 100.0f, 3, 2);
    CHECK(near_key < middle_key);
    CHECK(middle_key < far_key);

    // The bucket is coarse: depths within a fraction of a percent share it.
    CHECK(make_sort_key(render_queue::opaque, 10.0f, 3, 2) == make_sort_key(render_queue::opaque, 10.001f, 3, 2));

    // Behind the camera clamps to the nearest bucket.
    CHECK(make_sort_key(render_queue::opaque, -4.0f, 3, 2) == make_sort_key(render_queue::opaque, 0.0f, 3, 2));
}

TEST_CASE("draw sort: transparent draws sort back to front whatever their pipeline")
{
    const uint64_t far_key = make_sort_key(render_queue::transparent, 100.0f, 9, 0);
    const uint64_t near_key = make_sort_key(render_queue::transparent, 1.0f, 1, 0);
    CHECK(far_key < near_key);

    // Depth is exact, not bucketed, in the transparent queue.
    CHECK(make_sort_key(render_queue::transparent, 10.001f, 1, 0) <
          make_sort_key(render_queue::transparent, 10.0f, 1, 0));
}

TEST_CASE("draw sort: every opaque draw sorts before every transparent one")
{
    const uint64_t opaque_key = make_sort_key(render_queue::opaque, 1.0e30f, 0xFFFFFF, 0xFFFF);
    const uint64_t transparent_key = make_sort_key(render_queue::transparent, 1.0e30f, 0, 0);
    CHECK(opaque_key < transparent_key);
}

TEST_CASE("draw sort: transmissive draws sort after the opaque ones and before the transparent ones")
{
    const uint64_t opaque_key = make_sort_key(render_queue::opaque, 1.0e30f, 0xFFFFFF, 0xFFFF);
    const uint64_t transmissive_key = make_sort_key(render_queue::transmissive, 0.0f, 0, 0);
    const uint64_t last_transmissive_key = make_sort_key(render_queue::transmissive, 1.0e30f, 0xFFFFFF, 0xFFFF);
    const uint64_t transparent_key = make_sort_key(render_queue::transparent, 1.0e30f, 0, 0);
    CHECK(opaque_key < transmissive_key);
    CHECK(last_transmissive_key < transparent_key);
    CHECK(rendering_engine::sort_key_queue(opaque_key) == render_queue::opaque);
    CHECK(rendering_engine::sort_key_queue(transmissive_key) == render_queue::transmissive);
    CHECK(rendering_engine::sort_key_queue(transparent_key) == render_queue::transparent);
}

TEST_CASE("draw sort: transmissive draws group by state like the opaque ones")
{
    const uint64_t far_first_pipeline = make_sort_key(render_queue::transmissive, 500.0f, 1, 0);
    const uint64_t near_second_pipeline = make_sort_key(render_queue::transmissive, 1.0f, 2, 0);
    CHECK(far_first_pipeline < near_second_pipeline);
}

TEST_CASE("draw sort: the order-independent queue sorts last, grouped by state before depth")
{
    // After every transparent draw, however near.
    const uint64_t transparent_key = make_sort_key(render_queue::transparent, 0.0f, 0xFFFFFF, 0xFFFF);
    const uint64_t order_independent_key = make_sort_key(render_queue::order_independent, 1.0e30f, 0, 0);
    CHECK(transparent_key < order_independent_key);
    CHECK(rendering_engine::sort_key_queue(order_independent_key) == render_queue::order_independent);

    // Keyed as the opaque queue is: by pipeline, then material, then depth.
    CHECK(make_sort_key(render_queue::order_independent, 500.0f, 1, 0) <
          make_sort_key(render_queue::order_independent, 1.0f, 2, 0));
    CHECK(make_sort_key(render_queue::order_independent, 500.0f, 3, 0) <
          make_sort_key(render_queue::order_independent, 1.0f, 3, 1));
}

TEST_CASE("draw sort: a material rank past the key's field saturates")
{
    const uint64_t last = make_sort_key(render_queue::opaque, 1.0f, 3, rendering_engine::max_material_rank);
    CHECK(make_sort_key(render_queue::opaque, 1.0f, 3, rendering_engine::max_material_rank + 7) == last);
    CHECK(make_sort_key(render_queue::opaque, 1.0f, 4, 0) > last);
}

TEST_CASE("draw sort: entries sort by key, then material rank, then submission index")
{
    std::vector<draw_sort_entry> entries;
    // Two transparent draws at one depth and pipeline: equal keys, so the
    // material rank orders them, then the index.
    const uint64_t tie = make_sort_key(render_queue::transparent, 5.0f, 2, 0);
    entries.push_back({tie, 4, 0});
    entries.push_back({tie, 1, 1});
    entries.push_back({tie, 1, 2});
    // An opaque draw submitted last still sorts first.
    entries.push_back({make_sort_key(render_queue::opaque, 5.0f, 2, 0), 0, 3});
    CHECK(sorted_indices(entries) == std::vector<uint32_t>{3, 1, 2, 0});
}

TEST_CASE("draw sort: sorting an interleaved opaque list by key cuts its binds")
{
    // Three materials over two pipelines, submitted near to far with the
    // states interleaved, as a depth-major order would leave them.
    struct submitted
    {
        float depth;
        uint64_t pipeline_id;
        uint32_t material_rank;
    };
    const std::vector<submitted> draws{
        {1.0f, 1, 0}, {2.0f, 2, 1}, {3.0f, 1, 2}, {4.0f, 1, 0}, {5.0f, 2, 1}, {6.0f, 1, 2}};

    std::vector<state> unsorted;
    std::vector<draw_sort_entry> entries;
    for (uint32_t i = 0; i < draws.size(); ++i)
    {
        unsorted.push_back({draws[i].pipeline_id, static_cast<int>(draws[i].material_rank)});
        entries.push_back(
            {make_sort_key(render_queue::opaque, draws[i].depth, draws[i].pipeline_id, draws[i].material_rank),
             draws[i].material_rank,
             i});
    }
    rendering_engine::sort_draw_entries(entries);
    std::vector<state> sorted;
    sorted.reserve(entries.size());
    for (const draw_sort_entry& entry : entries)
    {
        sorted.push_back({draws[entry.index].pipeline_id, static_cast<int>(draws[entry.index].material_rank)});
    }

    const bind_counts before = count_binds(unsorted);
    const bind_counts after = count_binds(sorted);
    CHECK(before.pipelines == 5);
    CHECK(before.materials == 6);
    CHECK(after.pipelines == 2);
    CHECK(after.materials == 3);

    // Within one state, the draws stay front to back.
    CHECK(entries[0].index == 0);
    CHECK(entries[1].index == 3);
}
