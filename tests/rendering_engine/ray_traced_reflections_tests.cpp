// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>

#include <core/math/mat4.hpp>
#include <core/math/vec2.hpp>
#include <core/math/vec3.hpp>
#include <rendering_engine/gpu/backend/null/null_device.hpp>
#include <rendering_engine/lighting/ray_tracing_scene.hpp>
#include <rendering_engine/passes/ray_traced_reflection_pass.hpp>
#include <rendering_engine/passes/ray_traced_reflections.hpp>

namespace
{
    namespace re = rendering_engine;
} // namespace

TEST_CASE("ray-traced reflections: the trace's weight fades out toward the roughness cutoff")
{
    CHECK(re::ray_traced_reflection_weight(0.0f) == doctest::Approx(1.0f));
    CHECK(re::ray_traced_reflection_weight(re::ray_traced_reflection_cutoff - re::ray_traced_reflection_fade) ==
          doctest::Approx(1.0f));
    CHECK(re::ray_traced_reflection_weight(re::ray_traced_reflection_cutoff - 0.5f * re::ray_traced_reflection_fade) ==
          doctest::Approx(0.5f));
    CHECK(re::ray_traced_reflection_weight(re::ray_traced_reflection_cutoff) == 0.0f);
    CHECK(re::ray_traced_reflection_weight(1.0f) == 0.0f);
    CHECK(re::ray_traced_reflection_weight(0.3f, 0.3f) == 0.0f);
}

TEST_CASE("ray-traced reflections: a visible GGX normal is a unit vector above the surface")
{
    const core::math::vec3 view = core::math::normalize(core::math::vec3{0.4f, -0.2f, 0.9f});
    for (const float alpha : {0.01f, 0.09f, 0.36f})
    {
        for (int i = 0; i < 16; ++i)
        {
            const core::math::vec2 u{(static_cast<float>(i) + 0.5f) / 16.0f,
                                     std::fmod(static_cast<float>(i) * 0.618f, 1.0f)};
            const core::math::vec3 half = re::sample_ggx_visible_normal(view, alpha, u);
            CHECK(core::math::length(half) == doctest::Approx(1.0f).epsilon(1e-4));
            CHECK(half.z >= 0.0f);
            // The eye sees every normal it draws.
            CHECK(core::math::dot(view, half) > 0.0f);
        }
    }
    // A mirror draws its normal, whatever the numbers.
    const core::math::vec3 mirror = re::sample_ggx_visible_normal(view, 1e-6f, core::math::vec2{0.7f, 0.2f});
    CHECK(mirror.z == doctest::Approx(1.0f).epsilon(1e-3));
}

TEST_CASE("ray-traced reflections: the ray is the view reflected about the half vector")
{
    const core::math::vec3 view = core::math::normalize(core::math::vec3{1.0f, 0.0f, 1.0f});
    const core::math::vec3 ray = re::reflect_about(view, core::math::vec3{0.0f, 0.0f, 1.0f});
    CHECK(ray.x == doctest::Approx(-view.x));
    CHECK(ray.y == doctest::Approx(0.0f));
    CHECK(ray.z == doctest::Approx(view.z));
}

TEST_CASE("ray-traced reflections: the history gives each of its frames an equal share up to its length")
{
    CHECK(re::ray_traced_reflection_temporal_weight(0) == doctest::Approx(1.0f));
    CHECK(re::ray_traced_reflection_temporal_weight(1) == doctest::Approx(0.5f));
    CHECK(re::ray_traced_reflection_temporal_weight(3) == doctest::Approx(0.25f));
    const float floor = 1.0f / static_cast<float>(re::ray_traced_reflection_max_history);
    CHECK(re::ray_traced_reflection_temporal_weight(re::ray_traced_reflection_max_history) == doctest::Approx(floor));
    CHECK(re::ray_traced_reflection_temporal_weight(1000) == doctest::Approx(floor));
}

TEST_CASE("ray-traced reflections: the history is kept only on the same surface")
{
    CHECK(re::ray_traced_reflection_history_kept(10.0f, 10.0f));
    CHECK(re::ray_traced_reflection_history_kept(10.0f,
                                                 10.0f * (1.0f + 0.9f * re::ray_traced_reflection_depth_tolerance)));
    CHECK_FALSE(re::ray_traced_reflection_history_kept(
        10.0f, 10.0f * (1.0f + 2.0f * re::ray_traced_reflection_depth_tolerance)));
    CHECK_FALSE(re::ray_traced_reflection_history_kept(10.0f, 0.0f));
    CHECK_FALSE(re::ray_traced_reflection_history_kept(0.0f, 10.0f));
}

TEST_CASE("ray-traced reflections: the spatial filter weighs a neighbour by how alike its surface is")
{
    const re::reflection_sample centre{5.0f, core::math::vec3{0.0f, 0.0f, 1.0f}, 0.2f};
    const float same = re::ray_traced_reflection_spatial_weight(centre, centre, 0.0f);
    CHECK(same == doctest::Approx(1.0f));
    CHECK(re::ray_traced_reflection_spatial_weight(centre, centre, 2.0f) < same);

    re::reflection_sample farther = centre;
    farther.view_depth = 6.0f;
    CHECK(re::ray_traced_reflection_spatial_weight(centre, farther, 1.0f) <
          re::ray_traced_reflection_spatial_weight(centre, centre, 1.0f));

    re::reflection_sample turned = centre;
    turned.normal = core::math::vec3{1.0f, 0.0f, 0.0f};
    CHECK(re::ray_traced_reflection_spatial_weight(centre, turned, 1.0f) == doctest::Approx(0.0f));

    re::reflection_sample rougher = centre;
    rougher.roughness = 0.5f;
    CHECK(re::ray_traced_reflection_spatial_weight(centre, rougher, 1.0f) <
          re::ray_traced_reflection_spatial_weight(centre, centre, 1.0f));

    re::reflection_sample empty = centre;
    empty.view_depth = 0.0f;
    CHECK(re::ray_traced_reflection_spatial_weight(centre, empty, 1.0f) == 0.0f);
}

TEST_CASE("ray-traced reflections: the trace's block holds the matrices, the frame, the ray and the ambient")
{
    const core::math::mat4 inverse_projection = core::math::translate(core::math::vec3{1.0f, 2.0f, 3.0f});
    const core::math::mat4 view_to_world = core::math::translate(core::math::vec3{4.0f, 5.0f, 6.0f});
    const auto params = re::pack_ray_traced_reflection_params(
        inverse_projection, view_to_world, 77u, 5u, core::math::vec3{0.1f, 0.2f, 0.3f}, true);
    for (size_t i = 0; i < 16; ++i)
    {
        CHECK(params[i] == inverse_projection.m[i]);
        CHECK(params[16 + i] == view_to_world.m[i]);
    }
    uint32_t seed = 0;
    uint32_t lights = 0;
    std::memcpy(&seed, &params[32], sizeof(seed));
    std::memcpy(&lights, &params[33], sizeof(lights));
    CHECK(seed == 77u);
    CHECK(lights == 5u);
    CHECK(params[34] == re::ray_traced_reflection_cutoff);
    CHECK(params[35] == re::ray_traced_reflection_fade);
    CHECK(params[36] == re::ray_traced_reflection_normal_offset);
    CHECK(params[37] == re::ray_traced_reflection_min_offset);
    CHECK(params[38] == re::ray_traced_reflection_ray_length);
    CHECK(params[40] == 0.1f);
    CHECK(params[41] == 0.2f);
    CHECK(params[42] == 0.3f);
    CHECK(params[43] == 1.0f);
    CHECK(re::pack_ray_traced_reflection_params(
              inverse_projection, view_to_world, 77u, 5u, core::math::vec3{0.0f, 0.0f, 0.0f}, false)[43] == 0.0f);
}

TEST_CASE("ray-traced reflections: the temporal block's depth row gives a point's view depth")
{
    const core::math::vec3 eye{0.0f, 1.0f, 5.0f};
    const core::math::mat4 view =
        core::math::look_at(eye, core::math::vec3{0.0f, 1.0f, 0.0f}, core::math::vec3{0.0f, 1.0f, 0.0f});
    const core::math::mat4 identity{1.0f};
    const auto params = re::pack_ray_traced_reflection_temporal_params(identity, identity, view, true);
    // A point 3 units in front of the eye.
    const core::math::vec3 point{0.0f, 1.0f, 2.0f};
    const float depth = params[32] * point.x + params[33] * point.y + params[34] * point.z + params[35];
    CHECK(depth == doctest::Approx(3.0f));
    CHECK(params[36] == 1.0f);
    CHECK(params[37] == static_cast<float>(re::ray_traced_reflection_max_history));
    CHECK(params[38] == re::ray_traced_reflection_depth_tolerance);
    CHECK(re::pack_ray_traced_reflection_temporal_params(identity, identity, view, false)[36] == 0.0f);
}

TEST_CASE("ray-traced reflections: without ray queries the pass builds nothing and never runs")
{
    rendering_engine::gpu::backend::null::null_device device;
    REQUIRE_FALSE(device.features().ray_query);
    re::ray_traced_reflection_pass pass{device};
    CHECK(std::string{pass.name()} == re::builtin_passes::ray_traced_reflections);
}

TEST_CASE("ray-traced reflections: a surface's reflectance packs its F0 and its roughness into one word")
{
    const uint32_t packed = re::pack_ray_tracing_reflectance(core::math::vec3{1.0f, 0.5f, 0.0f}, 0.25f);
    CHECK((packed & 0xffu) == 255u);
    CHECK(((packed >> 8u) & 0xffu) == 128u);
    CHECK(((packed >> 16u) & 0xffu) == 0u);
    CHECK((packed >> 24u) == 64u);
    // Out of range values are clamped.
    CHECK(re::pack_ray_tracing_reflectance(core::math::vec3{2.0f, -1.0f, 0.0f}, 3.0f) == (255u | (255u << 24u)));
    // A material the tracer does not know is a rough dielectric.
    const uint32_t unknown = re::ray_tracing_surface_reflectance(nullptr);
    CHECK((unknown & 0xffu) == 10u);
    CHECK((unknown >> 24u) == 255u);
}
