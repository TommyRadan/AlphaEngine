// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cstdint>
#include <vector>

#include <assets/mesh_data.hpp>
#include <core/math/aabb.hpp>
#include <core/math/mat4.hpp>
#include <core/math/math.hpp>
#include <core/math/vec3.hpp>
#include <rendering_engine/mesh_lod.hpp>

namespace
{
    // Four levels whose errors double, the full mesh first.
    const std::vector<assets::mesh_lod> k_levels{
        {0, 3000, 0.0f}, {3000, 1500, 0.01f}, {4500, 750, 0.02f}, {5250, 375, 0.04f}};

    // A unit box centred at @p x along the view axis.
    core::math::aabb box_at(float x)
    {
        return {core::math::vec3{x - 0.5f, -0.5f, -0.5f}, core::math::vec3{x + 0.5f, 0.5f, 0.5f}};
    }

    // A view from the origin where one unit at distance 1 covers 500 pixels.
    rendering_engine::lod_view view()
    {
        rendering_engine::lod_view result;
        result.enabled = true;
        result.pixels_per_unit = 500.0f;
        result.error_pixels = 1.0f;
        result.hysteresis = 0.25f;
        return result;
    }

    std::uint32_t select(float x, std::uint32_t current, const rendering_engine::lod_view& v = view())
    {
        return rendering_engine::select_lod(k_levels, box_at(x), core::math::mat4{1.0f}, v, current);
    }
} // namespace

TEST_CASE("mesh lod: a mesh draws coarser levels the further away it is")
{
    // The sphere around the box reaches 0.87 units towards the eye; level i
    // shows error_i * 500 / (distance - 0.87) pixels.
    CHECK(select(2.0f, 0) == 0);
    CHECK(select(5.0f, 0) == 0);
    CHECK(select(8.0f, 0) == 1);
    CHECK(select(20.0f, 0) == 2);
    CHECK(select(30.0f, 0) == 3);
    CHECK(select(600.0f, 0) == 3);
}

TEST_CASE("mesh lod: a mesh near a threshold keeps its level until the margin is passed")
{
    // At 11 units level 2 shows 0.99 pixels: under the threshold but not the
    // 0.75 pixel margin, so a mesh drawing level 0 coarsens only to level 1,
    // which shows 0.49.
    CHECK(select(11.0f, 0) == 1);
    CHECK(select(11.0f, 2) == 2);
    // At 6 units level 1 shows 0.97 pixels: under the threshold but not the
    // margin, so a mesh drawing level 0 keeps it, and one drawing level 1
    // keeps that.
    CHECK(select(6.0f, 0) == 0);
    CHECK(select(6.0f, 1) == 1);
    // Closer still, level 1 passes the threshold and the mesh refines at once.
    CHECK(select(5.0f, 1) == 0);
}

TEST_CASE("mesh lod: a scaled placement scales the error, and a disabled view or one level draws the full mesh")
{
    const core::math::mat4 doubled = core::math::scale(core::math::mat4{1.0f}, core::math::vec3{2.0f, 2.0f, 2.0f});
    CHECK(rendering_engine::select_lod(k_levels, box_at(14.0f), doubled, view(), 0) == 0);

    rendering_engine::lod_view off = view();
    off.enabled = false;
    CHECK(select(600.0f, 0, off) == 0);

    const std::vector<assets::mesh_lod> single{{0, 300, 0.0f}};
    CHECK(rendering_engine::select_lod(single, box_at(600.0f), core::math::mat4{1.0f}, view(), 0) == 0);

    // Inside the mesh's sphere the full level draws.
    CHECK(select(0.2f, 3) == 0);
}
