// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cmath>

#include <core/math/math.hpp>
#include <rendering_engine/view_depth.hpp>

namespace
{
    namespace math = core::math;
    namespace re = rendering_engine;

    constexpr float field_of_view = 1.0f;
    constexpr float aspect = 16.0f / 9.0f;
    constexpr float near_plane = 0.5f;
    constexpr float far_plane = 2000.0f;

    math::mat4 perspective_view()
    {
        return math::perspective_reversed(field_of_view, aspect, near_plane, far_plane);
    }

    math::mat4 orthographic_view()
    {
        return math::ortho_reversed(-5.0f, 5.0f, -4.0f, 4.0f, near_plane, far_plane);
    }

    // The NDC position @p projection puts the view-space @p point at, its z the depth stored for it.
    math::vec3 project(const math::mat4& projection, const math::vec3& point)
    {
        const math::vec4 clip = projection * math::vec4{point, 1.0f};
        return math::vec3{clip.x, clip.y, clip.z} / clip.w;
    }

    void check_close(const math::vec3& point, const math::vec3& expected, float tolerance)
    {
        CHECK(math::length(point - expected) <= tolerance * math::length(expected));
    }
} // namespace

TEST_CASE("view depth: the camera's planes land on the convention's two ends")
{
    for (const math::mat4& projection : {perspective_view(), orthographic_view()})
    {
        CHECK(project(projection, {0.0f, 0.0f, -near_plane}).z == doctest::Approx(re::view_depth_near));
        CHECK(project(projection, {0.0f, 0.0f, -far_plane}).z == doctest::Approx(re::view_depth_far));
    }
}

TEST_CASE("view depth: only the cleared depth is background")
{
    CHECK(re::depth_is_background(re::view_depth_far));
    CHECK_FALSE(re::depth_is_background(re::view_depth_near));
    CHECK_FALSE(re::depth_is_background(project(perspective_view(), {0.0f, 0.0f, -0.99f * far_plane}).z));
}

TEST_CASE("view depth: a nearer surface has the nearer depth")
{
    const float near_surface = project(perspective_view(), {0.0f, 0.0f, -3.0f}).z;
    const float far_surface = project(perspective_view(), {0.0f, 0.0f, -4.0f}).z;
    CHECK(re::depth_is_nearer(near_surface, far_surface));
    CHECK_FALSE(re::depth_is_nearer(far_surface, near_surface));
    CHECK_FALSE(re::depth_is_nearer(near_surface, near_surface));
    CHECK_FALSE(re::depth_is_nearer(near_surface, far_surface, 2.0f * std::abs(near_surface - far_surface)));
}

TEST_CASE("view depth: a depth turns back into the distance it came from")
{
    const math::mat4 projection = perspective_view();
    const math::mat4 inverse_projection = math::inverse(projection);
    for (const float distance : {near_plane, 1.0f, 5.0f, 60.0f, 500.0f})
    {
        CAPTURE(distance);
        const float depth = project(projection, {0.0f, 0.0f, -distance}).z;
        CHECK(re::linearize_depth(depth, near_plane, far_plane) == doctest::Approx(distance).epsilon(1e-3));
        CHECK(re::unproject_view_depth(inverse_projection, depth) == doctest::Approx(distance).epsilon(1e-3));
    }
    CHECK(re::linearize_depth(re::view_depth_far, near_plane, far_plane) == doctest::Approx(far_plane));

    const math::mat4 orthographic = orthographic_view();
    const float depth = project(orthographic, {0.0f, 0.0f, -20.0f}).z;
    CHECK(re::unproject_view_depth(math::inverse(orthographic), depth) == doctest::Approx(20.0f).epsilon(1e-3));
}

TEST_CASE("view depth: a projected point unprojects to itself")
{
    const math::vec3 point{3.0f, -2.0f, -30.0f};
    for (const math::mat4& projection : {perspective_view(), orthographic_view()})
    {
        const math::vec3 ndc = project(projection, point);
        check_close(re::unproject_point(math::inverse(projection), {ndc.x, ndc.y}, ndc.z), point, 1e-3f);
    }
}

TEST_CASE("view depth: a pixel's ray runs from the near plane through what it sees")
{
    const math::vec3 point{3.0f, -2.0f, -30.0f};
    for (const math::mat4& projection : {perspective_view(), orthographic_view()})
    {
        const math::vec3 ndc = project(projection, point);
        const math::mat4 inverse_projection = math::inverse(projection);
        const math::vec3 start = re::unproject_point(inverse_projection, {ndc.x, ndc.y}, re::view_depth_near);
        const math::vec3 ray = math::normalize(re::unproject_ray(inverse_projection, {ndc.x, ndc.y}));
        CHECK(start.z == doctest::Approx(-near_plane).epsilon(1e-3));
        CHECK(ray.z < 0.0f);
        check_close(start + ray * math::length(point - start), point, 1e-3f);
    }
}
