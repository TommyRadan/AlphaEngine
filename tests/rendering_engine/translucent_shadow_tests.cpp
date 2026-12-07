// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cstdint>
#include <initializer_list>

#include <core/math/vec3.hpp>
#include <rendering_engine/passes/translucent_shadow.hpp>

using core::math::vec3;
using rendering_engine::translucent_shadow_combine;
using rendering_engine::translucent_shadow_covers;
using rendering_engine::translucent_shadow_dither_threshold;
using rendering_engine::translucent_shadow_texel;
using rendering_engine::translucent_shadow_tint;
using rendering_engine::translucent_shadow_transmittance;

namespace
{
    // The share of the texels of a @p size x @p size block a dithered
    // caster of @p opacity covers.
    float covered_share(float opacity, uint32_t size)
    {
        uint32_t covered = 0;
        for (uint32_t y = 0; y < size; ++y)
        {
            for (uint32_t x = 0; x < size; ++x)
            {
                covered += translucent_shadow_covers(opacity, x, y) ? 1u : 0u;
            }
        }
        return static_cast<float>(covered) / static_cast<float>(size * size);
    }

    void check_near(const vec3& a, const vec3& b)
    {
        CHECK(a.x == doctest::Approx(b.x));
        CHECK(a.y == doctest::Approx(b.y));
        CHECK(a.z == doctest::Approx(b.z));
    }
} // namespace

TEST_CASE("translucent shadows: the dither threshold lies in [0, 1)")
{
    for (uint32_t y = 0; y < 64; ++y)
    {
        for (uint32_t x = 0; x < 64; ++x)
        {
            const float threshold = translucent_shadow_dither_threshold(x, y);
            CHECK(threshold >= 0.0f);
            CHECK(threshold < 1.0f);
        }
    }
}

TEST_CASE("translucent shadows: a dithered caster covers as many texels as it is opaque")
{
    CHECK(covered_share(0.0f, 64) == 0.0f);
    CHECK(covered_share(1.0f, 64) == 1.0f);
    for (const float opacity : {0.1f, 0.25f, 0.5f, 0.75f, 0.9f})
    {
        CHECK(covered_share(opacity, 64) == doctest::Approx(opacity).epsilon(0.03));
    }
    // A more opaque caster covers every texel a less opaque one does.
    for (uint32_t y = 0; y < 16; ++y)
    {
        for (uint32_t x = 0; x < 16; ++x)
        {
            if (translucent_shadow_covers(0.3f, x, y))
            {
                CHECK(translucent_shadow_covers(0.6f, x, y));
            }
        }
    }
}

TEST_CASE("translucent shadows: the dither spreads its coverage over every few texels")
{
    // Every 4x4 block of a half-opaque caster's texels holds some covered
    // and some open ones, so the receivers' filter sees no large holes.
    for (uint32_t by = 0; by < 64; by += 4)
    {
        for (uint32_t bx = 0; bx < 64; bx += 4)
        {
            uint32_t covered = 0;
            for (uint32_t y = by; y < by + 4; ++y)
            {
                for (uint32_t x = bx; x < bx + 4; ++x)
                {
                    covered += translucent_shadow_covers(0.5f, x, y) ? 1u : 0u;
                }
            }
            CHECK(covered >= 4);
            CHECK(covered <= 12);
        }
    }
}

TEST_CASE("translucent shadows: a coloured caster lets all the light through where clear, its colour where opaque")
{
    const vec3 red{1.0f, 0.2f, 0.1f};
    check_near(translucent_shadow_transmittance(red, 0.0f), vec3{1.0f, 1.0f, 1.0f});
    check_near(translucent_shadow_transmittance(red, 1.0f), red);
    check_near(translucent_shadow_transmittance(red, 0.5f), vec3{1.0f, 0.6f, 0.55f});
    // Out-of-range colours and opacities are held to [0, 1].
    check_near(translucent_shadow_transmittance(vec3{2.0f, -1.0f, 0.5f}, 3.0f), vec3{1.0f, 0.0f, 0.5f});
}

TEST_CASE("translucent shadows: the transmittance map keeps the least of its casters whatever their order")
{
    const vec3 red = translucent_shadow_transmittance(vec3{1.0f, 0.0f, 0.0f}, 0.8f);
    const vec3 green = translucent_shadow_transmittance(vec3{0.0f, 1.0f, 0.0f}, 0.5f);
    translucent_shadow_texel forward{};
    forward = translucent_shadow_combine(forward, red, 0.4f);
    forward = translucent_shadow_combine(forward, green, 0.6f);
    translucent_shadow_texel backward{};
    backward = translucent_shadow_combine(backward, green, 0.6f);
    backward = translucent_shadow_combine(backward, red, 0.4f);
    check_near(forward.transmittance, backward.transmittance);
    CHECK(forward.depth == backward.depth);
    CHECK(forward.depth == doctest::Approx(0.4f));
    check_near(forward.transmittance, vec3{0.5f, 0.2f, 0.2f});

    // A cleared texel lets all the light through, at the far plane.
    const translucent_shadow_texel cleared{};
    check_near(cleared.transmittance, vec3{1.0f, 1.0f, 1.0f});
    CHECK(cleared.depth == 1.0f);
}

TEST_CASE("translucent shadows: only a receiver behind the nearest coloured caster takes its colour")
{
    translucent_shadow_texel texel{};
    texel = translucent_shadow_combine(texel, vec3{0.2f, 0.4f, 1.0f}, 0.5f);
    // Behind the glass.
    check_near(translucent_shadow_tint(texel, 0.7f, 0.002f), vec3{0.2f, 0.4f, 1.0f});
    // In front of it, and on it, within the bias.
    check_near(translucent_shadow_tint(texel, 0.3f, 0.002f), vec3{1.0f, 1.0f, 1.0f});
    check_near(translucent_shadow_tint(texel, 0.5015f, 0.002f), vec3{1.0f, 1.0f, 1.0f});
    // The bias never falls below the map's precision.
    check_near(translucent_shadow_tint(texel, 0.5005f, 0.0f), vec3{1.0f, 1.0f, 1.0f});
    // A texel no caster reached lets every receiver take all the light.
    check_near(translucent_shadow_tint(translucent_shadow_texel{}, 0.99f, 0.002f), vec3{1.0f, 1.0f, 1.0f});
}
