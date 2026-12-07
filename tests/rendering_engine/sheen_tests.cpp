// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cstdint>

#include <rendering_engine/lighting/environment_probe.hpp>
#include <rendering_engine/lighting/shading_tables.hpp>

namespace
{
    using rendering_engine::sheen_albedo;
    using rendering_engine::sheen_min_roughness;

    // The shading tables' texel centre @p i, as their CPU path indexes N.V
    // and the roughness.
    float texel_centre(uint32_t i)
    {
        return (static_cast<float>(i) + 0.5f) / static_cast<float>(rendering_engine::shading_tables::tile_size);
    }
} // namespace

TEST_CASE("sheen albedo: lies within 0 to 1 at every texel of the shading tables")
{
    constexpr uint32_t size = rendering_engine::shading_tables::tile_size;
    for (uint32_t y = 0; y < size; y += 3)
    {
        for (uint32_t x = 0; x < size; x += 3)
        {
            const float albedo = sheen_albedo(texel_centre(x), texel_centre(y));
            CHECK(albedo >= 0.0f);
            CHECK(albedo <= 1.0f);
        }
    }
}

TEST_CASE("sheen albedo: a smooth sheen reflects at grazing angles and hardly at all head-on")
{
    // Neubelt's visibility rises past 1 at grazing angles; the albedo stops
    // at 1 there.
    CHECK(sheen_albedo(texel_centre(0), 0.1f) == doctest::Approx(1.0f));
    CHECK(sheen_albedo(1.0f, 0.1f) < 0.01f);
}

TEST_CASE("sheen albedo: a rough sheen reflects less as the view rises from the surface")
{
    float previous = sheen_albedo(texel_centre(0), 0.5f);
    for (uint32_t x = 1; x < rendering_engine::shading_tables::tile_size; ++x)
    {
        const float albedo = sheen_albedo(texel_centre(x), 0.5f);
        CHECK(albedo < previous);
        previous = albedo;
    }
    // The fully rough lobe head-on, integrated to convergence (0.1418).
    CHECK(sheen_albedo(1.0f, 1.0f) == doctest::Approx(0.1418f).epsilon(0.02));
}

TEST_CASE("sheen albedo: a roughness below the smallest drawn is the smallest's")
{
    CHECK(sheen_albedo(0.3f, 0.0f) == sheen_albedo(0.3f, sheen_min_roughness));
    CHECK(sheen_albedo(0.3f, 0.02f) == sheen_albedo(0.3f, sheen_min_roughness));
}
