// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cmath>
#include <cstddef>

#include <core/math/mat4.hpp>
#include <core/math/vec3.hpp>
#include <core/math/vec4.hpp>
#include <rendering_engine/renderables/draw_data.hpp>

namespace
{
    namespace math = core::math;
    using rendering_engine::gpu_draw_data;

    bool near(float a, float b)
    {
        return a == doctest::Approx(b).epsilon(1e-5);
    }
} // namespace

TEST_CASE("draw data: the record keeps the std430 layout per_draw.hlsli reads")
{
    CHECK(sizeof(gpu_draw_data) == 208);
    CHECK(offsetof(gpu_draw_data, model) == 0);
    CHECK(offsetof(gpu_draw_data, normal) == 64);
    CHECK(offsetof(gpu_draw_data, previous_model) == 128);
    CHECK(offsetof(gpu_draw_data, first_joint) == 192);
    CHECK(offsetof(gpu_draw_data, previous_first_joint) == 196);
    CHECK(offsetof(gpu_draw_data, joint_count) == 200);
    CHECK(offsetof(gpu_draw_data, flags) == 204);
    CHECK(rendering_engine::per_draw_push_constant_range().size == 4);
}

TEST_CASE("draw data: the normal matrix is the inverse-transpose of the model's 3x3, widened")
{
    const math::mat4 model = math::translate(math::vec3{1.0f, 2.0f, 3.0f}) * math::scale(math::vec3{2.0f, 4.0f, 0.5f});
    const math::mat4 normal = rendering_engine::normal_matrix(model);

    // A non-uniform scale is inverted on each axis; the translation does not
    // reach the normal, and the widened row and column are the identity's.
    CHECK(near(normal.m[0], 0.5f));
    CHECK(near(normal.m[5], 0.25f));
    CHECK(near(normal.m[10], 2.0f));
    CHECK(normal.m[12] == 0.0f);
    CHECK(normal.m[13] == 0.0f);
    CHECK(normal.m[14] == 0.0f);
    CHECK(normal.m[15] == 1.0f);

    // A surface normal stays perpendicular to a tangent the model maps.
    const math::vec4 tangent = model * math::vec4{1.0f, 1.0f, 0.0f, 0.0f};
    const math::vec4 surface_normal = normal * math::vec4{1.0f, -1.0f, 0.0f, 0.0f};
    const float dot = tangent.x * surface_normal.x + tangent.y * surface_normal.y + tangent.z * surface_normal.z;
    CHECK(std::fabs(dot) < 1e-5f);
}

TEST_CASE("draw data: a singular model falls back to its own 3x3 rather than NaNs")
{
    const math::mat4 flat = math::scale(math::vec3{1.0f, 0.0f, 1.0f});
    const math::mat4 normal = rendering_engine::normal_matrix(flat);
    CHECK(normal.m[0] == 1.0f);
    CHECK(normal.m[5] == 0.0f);
    CHECK(normal.m[10] == 1.0f);
}

TEST_CASE("draw data: a mirroring model is detected by its determinant")
{
    CHECK_FALSE(rendering_engine::is_mirrored(math::scale(math::vec3{2.0f, 2.0f, 2.0f})));
    CHECK(rendering_engine::is_mirrored(math::scale(math::vec3{-1.0f, 1.0f, 1.0f})));
    CHECK_FALSE(rendering_engine::is_mirrored(math::scale(math::vec3{-1.0f, -1.0f, 1.0f})));
}

TEST_CASE("draw data: a record is flagged moved only when its placement changed")
{
    const math::mat4 here = math::translate(math::vec3{0.0f, 1.0f, 0.0f});
    const math::mat4 there = math::translate(math::vec3{0.5f, 1.0f, 0.0f});

    const gpu_draw_data still = rendering_engine::make_draw_data(here, rendering_engine::normal_matrix(here), here);
    CHECK((still.flags & rendering_engine::draw_data_flags::moved) == 0);
    CHECK(still.model == here);
    CHECK(still.previous_model == here);

    const gpu_draw_data moving = rendering_engine::make_draw_data(there, rendering_engine::normal_matrix(there), here);
    CHECK((moving.flags & rendering_engine::draw_data_flags::moved) != 0);
    CHECK(moving.model == there);
    CHECK(moving.previous_model == here);
    CHECK(moving.joint_count == 0);
}
