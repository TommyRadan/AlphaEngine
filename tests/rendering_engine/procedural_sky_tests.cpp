// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cmath>
#include <cstddef>

#include <core/math/math.hpp>
#include <rendering_engine/lighting/environment_probe.hpp>
#include <rendering_engine/lighting/procedural_sky.hpp>

namespace math = core::math;

TEST_CASE("procedural sky: a cube face's centre texel faces along its axis")
{
    const math::vec3 axes[6] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
    for (int face = 0; face < 6; ++face)
    {
        const math::vec3 direction = rendering_engine::cube_face_direction(face, 0.5f, 0.5f);
        CHECK(math::length(direction - axes[face]) == doctest::Approx(0.0f));
    }
}

TEST_CASE("procedural sky: the horizon, the ground and the sun read as the model says")
{
    const rendering_engine::procedural_sky sky{};
    // Facing away from the sun, a level direction is the horizon colour and a downward one the ground colour.
    const math::vec3 level = rendering_engine::sky_radiance(sky, math::vec3{-1.0f, 0.0f, 0.0f});
    CHECK(math::length(level - sky.horizon) == doctest::Approx(0.0f));
    const math::vec3 down = rendering_engine::sky_radiance(sky, math::vec3{0.0f, 0.0f, -1.0f});
    CHECK(math::length(down - sky.ground) == doctest::Approx(0.0f));
    // Toward the sun the disk and the glow add their full intensity on top of the gradient.
    const math::vec3 sun = math::normalize(sky.sun_direction);
    const math::vec3 gradient = math::lerp(sky.horizon, sky.zenith, std::pow(sun.z, sky.zenith_exponent));
    const math::vec3 at_sun = rendering_engine::sky_radiance(sky, sun);
    const math::vec3 expected = gradient + sky.sun_color * (sky.sun_intensity + sky.glow_intensity);
    CHECK(math::length(at_sun - expected) == doctest::Approx(0.0f).epsilon(1e-4));
}

TEST_CASE("procedural sky: the faces hold a texel of radiance per face texel, alpha one")
{
    rendering_engine::procedural_sky sky{};
    sky.sun_intensity = 0.0f;
    sky.glow_intensity = 0.0f;
    const auto faces = rendering_engine::generate_sky_faces(sky, 4);
    for (const auto& face : faces)
    {
        REQUIRE(face.size() == std::size_t{4 * 4 * 4});
        for (std::size_t texel = 0; texel < 16; ++texel)
        {
            CHECK(face[texel * 4 + 3] == 1.0f);
        }
    }
    // The -Z face looks at the ground everywhere, so it is less blue than the +Z face, which looks at the zenith.
    CHECK(faces[5][2] < faces[4][2]);
}
