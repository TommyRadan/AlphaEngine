// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <initializer_list>

#include <core/math/mat4.hpp>
#include <core/math/vec2.hpp>
#include <core/math/vec3.hpp>
#include <core/math/vec4.hpp>
#include <rendering_engine/passes/motion_vectors.hpp>
#include <rendering_engine/passes/projection_jitter.hpp>

namespace
{
    namespace math = core::math;
    namespace re = rendering_engine;

    constexpr float tolerance = 1e-4f;

    math::mat4 camera_projection()
    {
        return math::perspective(1.0f, 16.0f / 9.0f, 0.1f, 100.0f);
    }

    math::mat4 camera_view(const math::vec3& eye)
    {
        return math::look_at(eye, eye + math::vec3{0.0f, 0.0f, -1.0f}, math::vec3{0.0f, 1.0f, 0.0f});
    }

    // The texture coordinate and scene depth the point @p clip lands on.
    void project(const math::vec4& clip, math::vec2& uv, float& depth)
    {
        uv = re::ndc_to_uv({clip.x / clip.w, clip.y / clip.w});
        depth = clip.z / clip.w;
    }
} // namespace

TEST_CASE("motion vectors: a camera that did not move reports no motion, whatever the jitter")
{
    const math::mat4 view_projection = camera_projection() * camera_view({1.0f, 2.0f, 3.0f});
    const math::mat4 reprojection = re::camera_reprojection(view_projection, view_projection);

    for (const math::vec2 jitter : {math::vec2{0.0f, 0.0f}, re::taa_jitter_ndc(3, 640, 360)})
    {
        for (const math::vec2 uv : {math::vec2{0.5f, 0.5f}, math::vec2{0.1f, 0.9f}, math::vec2{0.8f, 0.2f}})
        {
            const math::vec2 motion = re::reprojected_motion(reprojection, uv, 0.7f, jitter);
            CHECK(motion.x == doctest::Approx(0.0f).epsilon(tolerance));
            CHECK(motion.y == doctest::Approx(0.0f).epsilon(tolerance));
        }
    }
}

TEST_CASE("motion vectors: the camera reprojection of a pixel matches the motion of the point under it")
{
    const math::mat4 projection = camera_projection();
    const math::mat4 previous = projection * camera_view({0.0f, 0.0f, 0.0f});
    const math::mat4 current = projection * camera_view({0.3f, -0.1f, 0.2f});
    const math::vec4 point{0.5f, 0.25f, -6.0f, 1.0f};

    math::vec2 uv{};
    float depth = 0.0f;
    project(current * point, uv, depth);
    const math::vec2 expected = re::clip_motion(current * point, previous * point);
    const math::vec2 motion =
        re::reprojected_motion(re::camera_reprojection(current, previous), uv, depth, math::vec2{0.0f, 0.0f});
    CHECK(motion.x == doctest::Approx(expected.x).epsilon(tolerance));
    CHECK(motion.y == doctest::Approx(expected.y).epsilon(tolerance));

    // The camera moved right, so the static point moved left on screen.
    CHECK(motion.x < 0.0f);
}

TEST_CASE("motion vectors: the jitter a pixel was rasterised with does not reach its motion")
{
    const math::mat4 projection = camera_projection();
    const math::mat4 view = camera_view({0.0f, 0.0f, 0.0f});
    const math::mat4 previous = projection * camera_view({-0.2f, 0.0f, 0.0f});
    const math::mat4 current = projection * view;
    const math::vec4 point{-1.0f, 0.5f, -4.0f, 1.0f};
    const math::mat4 reprojection = re::camera_reprojection(current, previous);

    math::vec2 uv{};
    float depth = 0.0f;
    project(current * point, uv, depth);
    const math::vec2 unjittered = re::reprojected_motion(reprojection, uv, depth, math::vec2{0.0f, 0.0f});

    // The same surface as a jittered raster saw it.
    const math::vec2 jitter = re::taa_jitter_ndc(5, 640, 360);
    math::vec2 jittered_uv{};
    float jittered_depth = 0.0f;
    project(re::jitter_projection(projection, jitter) * view * point, jittered_uv, jittered_depth);
    const math::vec2 motion = re::reprojected_motion(reprojection, jittered_uv, jittered_depth, jitter);
    CHECK(motion.x == doctest::Approx(unjittered.x).epsilon(tolerance));
    CHECK(motion.y == doctest::Approx(unjittered.y).epsilon(tolerance));
}

TEST_CASE("motion vectors: an object moving under a still camera moves the way it went")
{
    const math::mat4 view_projection = camera_projection() * camera_view({0.0f, 0.0f, 0.0f});
    const math::mat4 previous_model = math::translate(math::vec3{0.0f, 0.0f, -5.0f});
    const math::mat4 model = math::translate(math::vec3{0.5f, 0.25f, -5.0f});
    const math::vec4 local{0.1f, 0.1f, 0.0f, 1.0f};

    const math::vec2 motion =
        re::clip_motion(view_projection * (model * local), view_projection * (previous_model * local));
    // Right on screen is +u, up in the world is -v (texture rows run down).
    CHECK(motion.x > 0.0f);
    CHECK(motion.y < 0.0f);

    const math::vec2 still = re::clip_motion(view_projection * (model * local), view_projection * (model * local));
    CHECK(still.x == 0.0f);
    CHECK(still.y == 0.0f);
}

TEST_CASE("motion vectors: a depth turns back into the view-space distance it came from")
{
    const math::mat4 projection = camera_projection();
    const math::mat4 inverse_projection = math::inverse(projection);
    for (const float distance : {0.5f, 5.0f, 60.0f})
    {
        const math::vec4 clip = projection * math::vec4{0.0f, 0.0f, -distance, 1.0f};
        CHECK(re::view_depth(inverse_projection, clip.z / clip.w) == doctest::Approx(distance).epsilon(1e-3));
    }

    const math::mat4 orthographic = math::ortho(-5.0f, 5.0f, -5.0f, 5.0f, 0.1f, 50.0f);
    const math::vec4 clip = orthographic * math::vec4{0.0f, 0.0f, -20.0f, 1.0f};
    CHECK(re::view_depth(math::inverse(orthographic), clip.z / clip.w) == doctest::Approx(20.0f).epsilon(1e-3));
}

TEST_CASE("motion vectors: a moved fragment writes only where it is the surface the scene depth holds")
{
    CHECK(re::object_fragment_visible(10.0f, 10.0f));
    CHECK(re::object_fragment_visible(9.0f, 10.0f));
    // A vertex stage that places the surface a hair further keeps it.
    CHECK(re::object_fragment_visible(10.05f, 10.0f));
    CHECK(re::object_fragment_visible(0.1005f, 0.1f));
    // A surface hidden behind another does not.
    CHECK_FALSE(re::object_fragment_visible(10.5f, 10.0f));
    CHECK_FALSE(re::object_fragment_visible(0.2f, 0.1f));
}

TEST_CASE("motion vectors: a moved point writes only on the pixels its own depth is in")
{
    CHECK(re::object_point_fragment_visible(10.0f, 10.0f));
    CHECK(re::object_point_fragment_visible(10.05f, 10.0f));
    CHECK(re::object_point_fragment_visible(9.95f, 10.0f));
    // Behind another surface, as for any draw.
    CHECK_FALSE(re::object_point_fragment_visible(10.5f, 10.0f));
    // In front of the surface around it: the overhang of a point drawn wider
    // than its material draws it, over the background or a farther mesh.
    CHECK_FALSE(re::object_point_fragment_visible(9.0f, 10.0f));
    CHECK_FALSE(re::object_point_fragment_visible(2.0f, 1000.0f));
}
