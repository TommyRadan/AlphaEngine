// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cmath>
#include <vector>

#include <core/math/math.hpp>
#include <rendering_engine/passes/screen_space_reflections.hpp>

namespace
{
    using core::math::vec2;
    using core::math::vec3;
    using core::math::vec4;

    constexpr float near_plane = 0.1f;
    constexpr float far_plane = 100.0f;

    core::math::mat4 lens_projection()
    {
        return core::math::perspective_reversed(1.0f, 1.0f, near_plane, far_plane);
    }

    // The NDC depth of a point @p view_depth in front of the camera.
    float ndc_depth(float view_depth)
    {
        const vec4 clip = lens_projection() * vec4{0.0f, 0.0f, -view_depth, 1.0f};
        return clip.z / clip.w;
    }

    // A 64x64 picture of the far plane, with columns [first, last) at
    // @p depth.
    struct picture
    {
        static constexpr uint32_t size = 64;
        std::vector<float> depths = std::vector<float>(size * size, far_plane);

        void column_band(uint32_t first, uint32_t last, float depth)
        {
            for (uint32_t y = 0; y < size; ++y)
            {
                for (uint32_t x = first; x < last; ++x)
                {
                    depths[y * size + x] = depth;
                }
            }
        }
    };

    rendering_engine::screen_space_ray horizontal_ray(float from_depth, float to_depth)
    {
        rendering_engine::screen_space_ray ray{};
        ray.start = vec3{0.1f, 0.5f, ndc_depth(from_depth)};
        ray.end = vec3{0.9f, 0.5f, ndc_depth(to_depth)};
        return ray;
    }

    // The shipped thickness (screen_space_reflection_settings), with steps
    // enough to cross the picture.
    rendering_engine::screen_space_trace trace_settings()
    {
        rendering_engine::screen_space_trace trace{};
        trace.max_steps = 256;
        trace.thickness = rendering_engine::screen_space_reflection_settings{}.thickness;
        trace.lens = rendering_engine::screen_space_reflection_lens(lens_projection());
        return trace;
    }

    void block(picture& scene, uint32_t x0, uint32_t y0, uint32_t x1, uint32_t y1, float depth)
    {
        for (uint32_t y = y0; y < y1; ++y)
        {
            for (uint32_t x = x0; x < x1; ++x)
            {
                scene.depths[y * picture::size + x] = depth;
            }
        }
    }
} // namespace

TEST_CASE("screen space reflections: the lens linearises a depth back to the view depth")
{
    const vec4 lens = rendering_engine::screen_space_reflection_lens(lens_projection());
    CHECK(lens.z == 1.0f);
    for (const float depth : {0.1f, 0.5f, 3.0f, 42.0f, 99.0f})
    {
        CHECK(rendering_engine::screen_space_view_depth(ndc_depth(depth), lens) ==
              doctest::Approx(depth).epsilon(1e-3));
    }

    const core::math::mat4 ortho = core::math::ortho_reversed(-1.0f, 1.0f, -1.0f, 1.0f, 1.0f, 21.0f);
    const vec4 flat = rendering_engine::screen_space_reflection_lens(ortho);
    CHECK(flat.z == 0.0f);
    const vec4 clip = ortho * vec4{0.0f, 0.0f, -6.0f, 1.0f};
    CHECK(rendering_engine::screen_space_view_depth(clip.z / clip.w, flat) == doctest::Approx(6.0f));
}

TEST_CASE("screen space reflections: every level holds the nearest depth beneath it, odd edges included")
{
    // 3x3: the single texel of level 1 takes in the odd row and column.
    const std::vector<float> depths{9.0f, 8.0f, 7.0f, 6.0f, 5.0f, 4.0f, 3.0f, 2.0f, 1.0f};
    const rendering_engine::nearest_depth_levels levels{depths, 3, 3};
    REQUIRE(levels.levels() == 2);
    CHECK(levels.width(1) == 1);
    CHECK(levels.at(1, 0, 0) == 1.0f);
    CHECK(levels.at(0, 2, 2) == 1.0f);
    // A texel outside the level reads its nearest edge.
    CHECK(levels.at(0, 5, -1) == 7.0f);

    // 5x2: the last texel of level 1 takes in the fifth column.
    const std::vector<float> five{9.0f, 9.0f, 9.0f, 9.0f, 1.0f, 9.0f, 9.0f, 9.0f, 9.0f, 9.0f};
    const rendering_engine::nearest_depth_levels five_by_two{five, 5, 2};
    REQUIRE(five_by_two.width(1) == 2);
    CHECK(five_by_two.at(1, 0, 0) == 9.0f);
    CHECK(five_by_two.at(1, 1, 0) == 1.0f);
    CHECK(five_by_two.at(2, 0, 0) == 1.0f);

    const std::vector<float> wide{4.0f, 3.0f, 8.0f, 9.0f, 5.0f, 6.0f, 7.0f, 2.0f};
    const rendering_engine::nearest_depth_levels four_by_two{wide, 4, 2};
    REQUIRE(four_by_two.levels() == 3);
    CHECK(four_by_two.at(1, 0, 0) == 3.0f);
    CHECK(four_by_two.at(1, 1, 0) == 2.0f);
    CHECK(four_by_two.at(2, 0, 0) == 2.0f);
}

TEST_CASE("screen space reflections: a reflection is clipped to the near plane and the picture")
{
    rendering_engine::screen_space_ray ray{};

    // Leaving through the right edge.
    REQUIRE(rendering_engine::clip_screen_space_ray(vec4{0.0f, 0.0f, 0.5f, 1.0f}, vec4{4.0f, 0.0f, 0.5f, 1.0f}, ray));
    CHECK(ray.start.x == doctest::Approx(0.5f));
    CHECK(ray.end.x == doctest::Approx(1.0f));
    CHECK(ray.end.y == doctest::Approx(0.5f));
    CHECK(ray.end.z == doctest::Approx(0.5f));

    // Upward in NDC is upward in the picture: towards texture row 0.
    REQUIRE(rendering_engine::clip_screen_space_ray(vec4{0.0f, 0.0f, 0.5f, 1.0f}, vec4{0.0f, 0.5f, 0.5f, 1.0f}, ray));
    CHECK(ray.end.y == doctest::Approx(0.25f));

    // Leaving through the left and the top edges.
    REQUIRE(rendering_engine::clip_screen_space_ray(vec4{0.0f, 0.0f, 0.5f, 1.0f}, vec4{-4.0f, 2.0f, 0.5f, 1.0f}, ray));
    CHECK(ray.end.x == doctest::Approx(0.0f));
    CHECK(ray.end.y == doctest::Approx(0.25f));
    REQUIRE(rendering_engine::clip_screen_space_ray(vec4{0.0f, 0.0f, 0.5f, 1.0f}, vec4{1.0f, 4.0f, 0.5f, 1.0f}, ray));
    CHECK(ray.end.y == doctest::Approx(0.0f));
    CHECK(ray.end.x == doctest::Approx(0.625f));

    // An end behind the camera is cut at the near plane, where w is still
    // above 0; one with w at or below 0 past that has no picture.
    REQUIRE(rendering_engine::clip_screen_space_ray(vec4{0.0f, 0.0f, 0.5f, 1.0f}, vec4{0.0f, 0.0f, 0.5f, -1.0f}, ray));
    CHECK(ray.end.z == doctest::Approx(1.0f));
    CHECK_FALSE(
        rendering_engine::clip_screen_space_ray(vec4{0.0f, 0.0f, 0.5f, 1.0f}, vec4{0.0f, 0.0f, -1.5f, -1.0f}, ray));

    // Towards the camera, cut at the near plane, where the depth is 1.
    REQUIRE(rendering_engine::clip_screen_space_ray(vec4{0.0f, 0.0f, 0.5f, 1.0f}, vec4{0.0f, 0.0f, 1.5f, 1.0f}, ray));
    CHECK(ray.end.z == doctest::Approx(1.0f));

    // A start outside the picture or before the near plane traces nothing.
    CHECK_FALSE(
        rendering_engine::clip_screen_space_ray(vec4{2.0f, 0.0f, 0.5f, 1.0f}, vec4{0.0f, 0.0f, 0.5f, 1.0f}, ray));
    CHECK_FALSE(
        rendering_engine::clip_screen_space_ray(vec4{0.0f, 0.0f, 1.5f, 1.0f}, vec4{0.0f, 0.0f, 0.5f, 1.0f}, ray));
}

TEST_CASE("screen space reflections: a trace hits the first surface it passes just behind")
{
    picture scene{};
    scene.column_band(40, 48, 10.0f);
    const rendering_engine::nearest_depth_levels levels{scene.depths, picture::size, picture::size};
    const rendering_engine::screen_space_hit hit =
        rendering_engine::trace_screen_space_ray(levels, horizontal_ray(5.0f, 20.0f), trace_settings());
    REQUIRE(hit.hit);
    const float texel = hit.uv.x * static_cast<float>(picture::size);
    CHECK(texel >= 40.0f);
    CHECK(texel < 42.0f);
    CHECK(hit.uv.y == doctest::Approx(0.5f));
    CHECK(hit.distance == doctest::Approx(texel - 6.4f).epsilon(0.05));
}

TEST_CASE("screen space reflections: a ray passes behind a surface thinner than its depth gap")
{
    picture scene{};
    // A pillar the ray passes far behind, then a wall it meets.
    scene.column_band(16, 20, 2.0f);
    scene.column_band(40, 48, 10.0f);
    const rendering_engine::nearest_depth_levels levels{scene.depths, picture::size, picture::size};
    const rendering_engine::screen_space_hit hit =
        rendering_engine::trace_screen_space_ray(levels, horizontal_ray(5.0f, 20.0f), trace_settings());
    REQUIRE(hit.hit);
    CHECK(hit.uv.x * static_cast<float>(picture::size) >= 40.0f);
}

TEST_CASE("screen space reflections: a diagonal ray meets what stands in a corner cell of a coarse step")
{
    picture scene{};
    block(scene, 32, 32, 34, 34, 8.0f);
    scene.column_band(58, 62, 20.0f);
    const rendering_engine::nearest_depth_levels levels{scene.depths, picture::size, picture::size};
    rendering_engine::screen_space_ray ray{};
    ray.start = vec3{0.05f, 0.05f, ndc_depth(6.0f)};
    ray.end = vec3{0.95f, 0.93f, ndc_depth(25.0f)};
    rendering_engine::screen_space_trace trace = trace_settings();
    trace.thickness = 2.0f;
    const rendering_engine::screen_space_hit hit = rendering_engine::trace_screen_space_ray(levels, ray, trace);
    REQUIRE(hit.hit);
    // The block, not the wall beyond it.
    CHECK(hit.uv.x * static_cast<float>(picture::size) == doctest::Approx(33.0f).epsilon(0.05));
}

TEST_CASE("screen space reflections: a vertical ray hits as a horizontal one does")
{
    picture scene{};
    block(scene, 0, 40, picture::size, 48, 10.0f);
    const rendering_engine::nearest_depth_levels levels{scene.depths, picture::size, picture::size};
    rendering_engine::screen_space_ray ray{};
    ray.start = vec3{0.5f, 0.1f, ndc_depth(5.0f)};
    ray.end = vec3{0.5f, 0.9f, ndc_depth(20.0f)};
    const rendering_engine::screen_space_hit hit =
        rendering_engine::trace_screen_space_ray(levels, ray, trace_settings());
    REQUIRE(hit.hit);
    const float row = hit.uv.y * static_cast<float>(picture::size);
    CHECK(row >= 40.0f);
    CHECK(row < 42.0f);
    CHECK(hit.uv.x == doctest::Approx(0.5f));
}

TEST_CASE("screen space reflections: a ray along a surface does not hit it, and a far surface still can be hit")
{
    // A ray running at the depth of the surface it lies on stays inside
    // the self bias.
    picture flat{};
    block(flat, 0, 0, picture::size, picture::size, 10.0f);
    const rendering_engine::nearest_depth_levels along{flat.depths, picture::size, picture::size};
    CHECK_FALSE(rendering_engine::trace_screen_space_ray(along, horizontal_ray(10.0f, 10.0f), trace_settings()).hit);

    // At 60 view units the self bias of the depth alone (0.12) would be
    // more than the thickness; it is held to half of it.
    picture far{};
    // The ray crosses 60 view units over texel 32, half a unit a texel.
    far.column_band(30, 40, 60.0f);
    const rendering_engine::nearest_depth_levels levels{far.depths, picture::size, picture::size};
    CHECK(rendering_engine::trace_screen_space_ray(levels, horizontal_ray(50.0f, 75.0f), trace_settings()).hit);
}

TEST_CASE("screen space reflections: a trace that meets nothing misses")
{
    picture scene{};
    const rendering_engine::nearest_depth_levels levels{scene.depths, picture::size, picture::size};
    CHECK_FALSE(rendering_engine::trace_screen_space_ray(levels, horizontal_ray(5.0f, 20.0f), trace_settings()).hit);

    // Towards the camera, in front of the wall throughout.
    scene.column_band(40, 48, 10.0f);
    const rendering_engine::nearest_depth_levels wall{scene.depths, picture::size, picture::size};
    CHECK_FALSE(rendering_engine::trace_screen_space_ray(wall, horizontal_ray(8.0f, 1.0f), trace_settings()).hit);

    // Out of steps before it reaches the wall.
    rendering_engine::screen_space_trace short_trace = trace_settings();
    short_trace.max_steps = 2;
    CHECK_FALSE(rendering_engine::trace_screen_space_ray(wall, horizontal_ray(5.0f, 20.0f), short_trace).hit);
}

TEST_CASE("screen space reflections: empty space is crossed in steps of the coarser levels")
{
    picture scene{};
    scene.column_band(60, 64, 36.0f);
    const rendering_engine::nearest_depth_levels levels{scene.depths, picture::size, picture::size};
    rendering_engine::screen_space_ray ray{};
    ray.start = vec3{0.01f, 0.5f, ndc_depth(20.0f)};
    ray.end = vec3{0.99f, 0.5f, ndc_depth(40.0f)};
    // Sixty texels from the wall: far fewer steps than texels reach it.
    rendering_engine::screen_space_trace trace = trace_settings();
    trace.max_steps = 24;
    trace.thickness = 5.0f;
    CHECK(rendering_engine::trace_screen_space_ray(levels, ray, trace).hit);
}

TEST_CASE("screen space reflections: roughness blurs a hit and fades it towards the roughest surfaces traced")
{
    CHECK(rendering_engine::screen_space_reflection_mip(0.0f, 300.0f, 8) == 0.0f);
    CHECK(rendering_engine::screen_space_reflection_mip(0.5f, 64.0f, 8) == doctest::Approx(4.0f));
    CHECK(rendering_engine::screen_space_reflection_mip(1.0f, 1.0e6f, 8) == 7.0f);

    const vec2 centre{0.5f, 0.5f};
    CHECK(rendering_engine::screen_space_reflection_confidence(centre, 0.1f, 0.5f) == 1.0f);
    CHECK(rendering_engine::screen_space_reflection_confidence(centre, 0.5f, 0.5f) == 0.0f);
    CHECK(rendering_engine::screen_space_reflection_confidence(centre, 0.4375f, 0.5f) == doctest::Approx(0.5f));
    CHECK(rendering_engine::screen_space_reflection_confidence(vec2{0.05f, 0.5f}, 0.1f, 0.5f) == doctest::Approx(0.5f));
    CHECK(rendering_engine::screen_space_reflection_confidence(vec2{1.0f, 0.5f}, 0.1f, 0.5f) == 0.0f);
    CHECK(rendering_engine::screen_space_reflection_confidence(centre, 0.1f, 0.0f) == 0.0f);
}

TEST_CASE("screen space reflections: the parameters block carries the settings and the history")
{
    rendering_engine::screen_space_reflection_settings settings{};
    settings.enabled = true;
    settings.max_distance = 12.0f;
    settings.thickness = 0.25f;
    settings.max_roughness = 0.4f;
    settings.max_steps = 32;
    CHECK(rendering_engine::screen_space_reflection_active(settings));
    const vec4 lens{1.0f, 2.0f, 1.0f, 0.0f};
    const rendering_engine::gpu_screen_space_reflection_params params =
        rendering_engine::pack_screen_space_reflection_params(settings, true, 9, 320, 180, lens);
    CHECK(params.trace == vec4{12.0f, 0.25f, 0.4f, 32.0f});
    CHECK(params.history == vec4{1.0f, 9.0f, 320.0f, 180.0f});
    CHECK(params.lens == lens);
    CHECK(rendering_engine::pack_screen_space_reflection_params(settings, false, 9, 320, 180, lens).history.x == 0.0f);

    settings.max_steps = 0;
    CHECK_FALSE(rendering_engine::screen_space_reflection_active(settings));
    CHECK_FALSE(rendering_engine::screen_space_reflection_active(rendering_engine::screen_space_reflection_settings{}));
}
