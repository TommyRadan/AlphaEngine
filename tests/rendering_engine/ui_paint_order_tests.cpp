// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cstdint>
#include <vector>

#include <rendering_engine/render_world.hpp>
#include <rendering_engine/renderables/draw_state.hpp>

namespace
{
    // A UI element tagged by the texture id of its one quad group, so the
    // test can read the paint order back without a GPU.
    rendering_engine::ui_element_data element(uint64_t tag)
    {
        rendering_engine::ui_element_data data{};
        rendering_engine::ui_quad_group group{};
        group.texture.id = tag;
        data.groups.push_back(group);
        return data;
    }

    std::vector<uint64_t> paint_order(const rendering_engine::render_world& world)
    {
        std::vector<uint64_t> tags;
        for (const rendering_engine::ui_proxy& proxy : world.ui_elements())
        {
            tags.push_back(proxy.data.groups.front().texture.id);
        }
        return tags;
    }
} // namespace

TEST_CASE("ui paint order: elements paint in creation order across destroys")
{
    rendering_engine::render_world world;
    world.create_ui_element(element(1));
    const auto second = world.create_ui_element(element(2));
    world.create_ui_element(element(3));
    CHECK(paint_order(world) == std::vector<uint64_t>{1, 2, 3});

    // Destroying one keeps the others in order; a new element paints on top.
    world.destroy_ui_element(second);
    world.create_ui_element(element(4));
    CHECK(paint_order(world) == std::vector<uint64_t>{1, 3, 4});

    // Rewriting an element keeps its place.
    world.set_ui_element(world.ui_element_at(0), element(5));
    CHECK(paint_order(world) == std::vector<uint64_t>{5, 3, 4});
}

TEST_CASE("ui paint order: overlapping elements with different materials draw in paint order")
{
    // Three overlapping elements on one ui pipeline: A below, B over it, A
    // again on top. The walk draws them as listed, rebinding the material
    // for each, rather than grouping the two A draws under B.
    const int material_a = 0;
    const int material_b = 0;
    const std::vector<const int*> painted{&material_a, &material_b, &material_a};

    rendering_engine::draw_state_tracker tracker;
    uint32_t pipeline_binds = 0;
    uint32_t material_binds = 0;
    for (const int* material : painted)
    {
        const rendering_engine::draw_state_change change = tracker.advance(7, material);
        pipeline_binds += change.pipeline ? 1u : 0u;
        material_binds += change.material ? 1u : 0u;
    }
    CHECK(pipeline_binds == 1);
    CHECK(material_binds == 3);
}
