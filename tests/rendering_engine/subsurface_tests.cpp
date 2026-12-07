// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>

#include <rendering_engine/lighting/subsurface.hpp>

namespace
{
    namespace re = rendering_engine;

    // The largest gap between the closed form and the integral over N.L
    // from -1 to 1, for one spread.
    float largest_error(float spread)
    {
        float error = 0.0f;
        for (int i = 0; i <= 80; ++i)
        {
            const float n_dot_l = -1.0f + 2.0f * static_cast<float>(i) / 80.0f;
            error = std::max(
                error,
                std::abs(re::subsurface_diffuse(n_dot_l, spread) - re::subsurface_diffuse_reference(n_dot_l, spread)));
        }
        return error;
    }
} // namespace

TEST_CASE("subsurface diffuse: a narrow profile draws the plain clamped cosine")
{
    for (const float n_dot_l : {-0.8f, -0.1f, 0.0f, 0.3f, 0.7f, 1.0f})
    {
        CHECK(re::subsurface_diffuse(n_dot_l, re::subsurface_min_spread) ==
              doctest::Approx(std::max(n_dot_l, 0.0f)).epsilon(0.002));
    }
}

TEST_CASE("subsurface diffuse: the closed form stays near the integral of the profile over the surface")
{
    CHECK(largest_error(0.05f) < 0.001f);
    CHECK(largest_error(0.2f) < 0.002f);
    CHECK(largest_error(0.5f) < 0.02f);
    CHECK(largest_error(re::subsurface_max_spread) < 0.09f);
}

TEST_CASE("subsurface diffuse: a wider profile carries light past the terminator and softens the lit side")
{
    // Past the terminator, the wider the spread the more light.
    CHECK(re::subsurface_diffuse(-0.2f, 0.1f) < re::subsurface_diffuse(-0.2f, 0.5f));
    CHECK(re::subsurface_diffuse(-0.2f, 0.5f) > 0.01f);
    // At the terminator itself, light where a plain cosine has none.
    CHECK(re::subsurface_diffuse(0.0f, 0.5f) > 0.1f);
    // Head-on, a little less than the plain cosine: the light is spread
    // towards the terminator.
    CHECK(re::subsurface_diffuse(1.0f, 0.5f) < 1.0f);
    CHECK(re::subsurface_diffuse(1.0f, 0.5f) > 0.8f);
    // It never falls as the light rises.
    float previous = 0.0f;
    for (int i = 0; i <= 40; ++i)
    {
        const float value = re::subsurface_diffuse(-1.0f + static_cast<float>(i) / 20.0f, 0.5f);
        CHECK(value >= previous - 1e-6f);
        previous = value;
    }
}

TEST_CASE("subsurface spread: the radius times each channel's share over the curvature, held to the drawn range")
{
    const core::math::vec3 spread = re::subsurface_spread({1.0f, 0.5f, 0.0f}, 0.01f, 20.0f);
    CHECK(spread.x == doctest::Approx(0.2f));
    CHECK(spread.y == doctest::Approx(0.1f));
    CHECK(spread.z == re::subsurface_min_spread);
    // A flat surface spreads nothing; a sharp one no more than the widest.
    CHECK(re::subsurface_spread({1.0f, 1.0f, 1.0f}, 0.01f, 0.0f).x == re::subsurface_min_spread);
    CHECK(re::subsurface_spread({1.0f, 1.0f, 1.0f}, 1.0f, 1000.0f).x == re::subsurface_max_spread);
}

TEST_CASE("subsurface shadow: the channels that scatter farthest reach farthest into the penumbra")
{
    const core::math::vec3 shadow = re::subsurface_shadow(0.25f, {1.0f, 0.4f, 0.0f});
    CHECK(shadow.x == doctest::Approx(0.5f));
    CHECK(shadow.x > shadow.y);
    CHECK(shadow.y > shadow.z);
    CHECK(shadow.z == doctest::Approx(0.25f));
    // Full light and full shadow stay as they are.
    CHECK(re::subsurface_shadow(1.0f, {1.0f, 1.0f, 1.0f}).x == doctest::Approx(1.0f));
    CHECK(re::subsurface_shadow(0.0f, {1.0f, 1.0f, 1.0f}).x == 0.0f);
}

TEST_CASE("subsurface terminator shadow: lifts the shadow only across the band the profile spreads over")
{
    const core::math::vec3 spread{0.3f, 0.1f, 0.05f};
    const float band = std::sin(0.3f);
    // Well on the lit side, the shadow map's shadow.
    CHECK(re::subsurface_terminator_shadow(0.0f, 0.9f, spread) == 0.0f);
    CHECK(re::subsurface_terminator_shadow(0.0f, band, spread) == 0.0f);
    // At and past the terminator, none.
    CHECK(re::subsurface_terminator_shadow(0.0f, 0.0f, spread) == 1.0f);
    CHECK(re::subsurface_terminator_shadow(0.0f, -0.2f, spread) == 1.0f);
    // Between, lifted part of the way.
    CHECK(re::subsurface_terminator_shadow(0.0f, 0.5f * band, spread) == doctest::Approx(0.5f));
    CHECK(re::subsurface_terminator_shadow(0.8f, 0.5f * band, spread) == doctest::Approx(0.8f));
}
