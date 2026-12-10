// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <string>

#include <core/math/math.hpp>
#include <rendering_engine/gpu/backend/null/null_device.hpp>
#include <rendering_engine/passes/distance_field_lighting.hpp>
#include <rendering_engine/passes/distance_field_lighting_pass.hpp>

namespace
{
    namespace re = rendering_engine;
    namespace math = core::math;

    // A sphere of radius r at c, as a field.
    struct sphere_field
    {
        math::vec3 centre{};
        float radius{1.0f};

        re::distance_field_sample operator()(const math::vec3& p) const
        {
            return {math::length(p - centre) - radius, false};
        }
    };
} // namespace

TEST_CASE("distance field lighting: the cones spread evenly over the hemisphere, the steps doubling")
{
    CHECK(re::distance_field_ao_cone(0).z == doctest::Approx(1.0f));
    math::vec3 sum{0.0f, 0.0f, 0.0f};
    for (uint32_t cone = 0; cone < re::distance_field_ao_cones; ++cone)
    {
        const math::vec3 direction = re::distance_field_ao_cone(cone);
        CHECK(math::length(direction) == doctest::Approx(1.0f));
        CHECK(direction.z > 0.0f);
        sum = sum + direction;
    }
    CHECK(sum.x == doctest::Approx(0.0f).epsilon(1e-5));
    CHECK(sum.y == doctest::Approx(0.0f).epsilon(1e-5));
    for (uint32_t step = 1; step < re::distance_field_ao_steps; ++step)
    {
        CHECK(re::distance_field_ao_step(step) == doctest::Approx(2.0f * re::distance_field_ao_step(step - 1)));
    }
    CHECK(re::distance_field_ao_step(0) == re::distance_field_ao_first_step);
    CHECK(re::distance_field_ao_falloff(0) == 1.0f);
    for (uint32_t step = 1; step < re::distance_field_ao_steps; ++step)
    {
        CHECK(re::distance_field_ao_falloff(step) < re::distance_field_ao_falloff(step - 1));
        CHECK(re::distance_field_ao_falloff(step) > 0.0f);
    }
}

TEST_CASE("distance field lighting: a cone sees the sky past open space and none past a ceiling it reaches")
{
    // Open space: every step as far from a surface as it is along the cone.
    std::array<float, re::distance_field_ao_steps> open{};
    for (uint32_t step = 0; step < re::distance_field_ao_steps; ++step)
    {
        open[step] = re::distance_field_ao_step(step);
    }
    CHECK(re::distance_field_cone_visibility(open) == doctest::Approx(1.0f));

    // A ceiling 0.3 above, the cone straight up: its first step already lies
    // inside it, and closes it.
    std::array<float, re::distance_field_ao_steps> ceiling{};
    for (uint32_t step = 0; step < re::distance_field_ao_steps; ++step)
    {
        ceiling[step] = 0.3f - re::distance_field_ao_step(step);
    }
    CHECK(re::distance_field_cone_visibility(ceiling) == doctest::Approx(0.0f));

    // The same ceiling further up only shades the cone: the steps that reach
    // it count less of their occlusion.
    std::array<float, re::distance_field_ao_steps> high{};
    for (uint32_t step = 0; step < re::distance_field_ao_steps; ++step)
    {
        high[step] = 3.0f - re::distance_field_ao_step(step);
    }
    const float shaded = re::distance_field_cone_visibility(high);
    CHECK(shaded > 0.0f);
    CHECK(shaded < 1.0f);
    CHECK(shaded == doctest::Approx(1.0f - re::distance_field_ao_falloff(3)));

    // A tilted cone over a flat surface it starts from stays open: its
    // steps are as high above the surface as the tilt leaves them.
    std::array<float, re::distance_field_ao_steps> flat{};
    for (uint32_t step = 0; step < re::distance_field_ao_steps; ++step)
    {
        flat[step] = re::distance_field_ao_step(step) * re::distance_field_ao_cone(1).z;
    }
    CHECK(re::distance_field_cone_visibility(flat) == doctest::Approx(1.0f));

    // A ceiling far above the cone's last step leaves it open; one that
    // narrows it partly occludes it.
    std::array<float, re::distance_field_ao_steps> narrowing{};
    for (uint32_t step = 0; step < re::distance_field_ao_steps; ++step)
    {
        narrowing[step] = 0.5f * re::distance_field_ao_step(step) * re::distance_field_ao_aperture;
    }
    CHECK(re::distance_field_cone_visibility(narrowing) == doctest::Approx(0.5f));
}

TEST_CASE("distance field lighting: the soft shadow is lit past open space and dark through an occluder")
{
    // A plane below: marching up never comes near a surface.
    const auto plane = [](const math::vec3& p) { return re::distance_field_sample{p.z, false}; };
    CHECK(re::distance_field_soft_shadow(math::vec3{0.0f, 0.0f, 0.5f}, math::vec3{0.0f, 0.0f, 1.0f}, 0.1f, plane) ==
          doctest::Approx(1.0f));

    // A sphere above: straight through its centre is fully shadowed, far
    // past it fully lit, and in between the penumbra grows with how far the
    // ray passes from it.
    const sphere_field sphere{math::vec3{0.0f, 0.0f, 10.0f}, 1.0f};
    const math::vec3 up{0.0f, 0.0f, 1.0f};
    CHECK(re::distance_field_soft_shadow(math::vec3{0.0f, 0.0f, 0.0f}, up, 0.1f, sphere) == 0.0f);
    CHECK(re::distance_field_soft_shadow(math::vec3{30.0f, 0.0f, 0.0f}, up, 0.1f, sphere) == doctest::Approx(1.0f));
    float previous = 0.0f;
    for (const float miss : {1.05f, 1.2f, 1.5f, 2.0f})
    {
        const float lit = re::distance_field_soft_shadow(math::vec3{miss, 0.0f, 0.0f}, up, 0.1f, sphere);
        CAPTURE(miss);
        CHECK(lit > previous);
        CHECK(lit <= 1.0f);
        previous = lit;
    }
    // The penumbra widens with the distance to the occluder: the same miss
    // is darker behind a further occluder, whose edge it sees at a smaller
    // angle.
    const sphere_field far_sphere{math::vec3{0.0f, 0.0f, 40.0f}, 1.0f};
    CHECK(re::distance_field_soft_shadow(math::vec3{1.2f, 0.0f, 0.0f}, up, 0.1f, far_sphere) <
          re::distance_field_soft_shadow(math::vec3{1.2f, 0.0f, 0.0f}, up, 0.1f, sphere));
}

TEST_CASE("distance field lighting: a field clamped to its reach casts no shadow and closes no cone")
{
    // Empty space as a level holds it: every distance its reach.
    const auto empty = [](const math::vec3&) { return re::distance_field_sample{8.0f, true}; };
    CHECK(re::distance_field_soft_shadow(math::vec3{0.0f, 0.0f, 0.0f}, math::vec3{0.0f, 0.0f, 1.0f}, 2.0f, empty) ==
          1.0f);
    // The same distances, taken as true ones, would darken the far end of
    // the march.
    const auto uncapped = [](const math::vec3&) { return re::distance_field_sample{8.0f, false}; };
    CHECK(re::distance_field_soft_shadow(math::vec3{0.0f, 0.0f, 0.0f}, math::vec3{0.0f, 0.0f, 1.0f}, 2.0f, uncapped) <
          1.0f);
    std::array<float, re::distance_field_ao_steps> open{};
    open.fill(std::numeric_limits<float>::infinity());
    CHECK(re::distance_field_cone_visibility(open) == 1.0f);
}

TEST_CASE("distance field lighting: the kernel's block holds the matrices, the light and the switches")
{
    const math::mat4 inverse_projection = math::translate(math::vec3{1.0f, 2.0f, 3.0f});
    const math::mat4 view_to_world = math::translate(math::vec3{4.0f, 5.0f, 6.0f});
    const auto params = re::pack_distance_field_lighting_params(
        inverse_projection, view_to_world, math::vec3{0.0f, 0.0f, -2.0f}, 1, 25.0f, true, false);
    CHECK(params[0] == inverse_projection.m[0]);
    CHECK(params[16 + 12] == view_to_world.m[12]);
    // Toward the light: the reverse of its direction, normalised.
    CHECK(params[32] == doctest::Approx(0.0f));
    CHECK(params[34] == doctest::Approx(1.0f));
    CHECK(params[35] == 1.0f);
    CHECK(params[36] == 25.0f);
    CHECK(params[37] == 1.0f);
    CHECK(params[38] == 0.0f);
}

TEST_CASE("distance field lighting: the kernel is made against its layout")
{
    rendering_engine::gpu::backend::null::null_device device;
    device.set_runs_compute(true);
    re::distance_field_lighting_pass pass{device, 25.0f, true, true};
    for (const std::string& error : device.pipeline_errors())
    {
        FAIL_CHECK(error);
    }
    CHECK(std::string{pass.name()} == re::builtin_passes::distance_field_lighting);
}
