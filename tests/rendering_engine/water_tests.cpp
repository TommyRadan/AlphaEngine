// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cmath>
#include <cstdint>

#include <core/math/constants.hpp>
#include <core/math/math.hpp>
#include <rendering_engine/water/water_waves.hpp>

namespace
{
    namespace math = core::math;

    // Three waves of different ways, lengths and steepness, sharp enough
    // together that their crests are kept to the bound.
    rendering_engine::water_wave_set choppy()
    {
        rendering_engine::water_wave_set waves{};
        waves[0] = {20.0f, 12.0f, 0.6f, 1.0f};
        waves[1] = {-35.0f, 7.0f, 0.35f, 0.9f};
        waves[2] = {110.0f, 4.0f, 0.15f, 0.8f};
        return waves;
    }
} // namespace

TEST_CASE("water waves: still water is flat and level")
{
    const rendering_engine::water_wave_set still{};
    const rendering_engine::water_displacement moved =
        rendering_engine::water_displace(still, math::vec2{3.0f, -7.0f}, 12.0f);
    CHECK(moved.offset.x == doctest::Approx(0.0f));
    CHECK(moved.offset.y == doctest::Approx(0.0f));
    CHECK(moved.offset.z == doctest::Approx(0.0f));
    CHECK(moved.normal.z == doctest::Approx(1.0f));
    const rendering_engine::water_surface_sample sample =
        rendering_engine::water_surface_at(still, math::vec2{3.0f, -7.0f}, 12.0f);
    CHECK(sample.height == doctest::Approx(0.0f));
    CHECK(sample.normal.z == doctest::Approx(1.0f));
    const math::vec2 reach = rendering_engine::water_wave_reach(still);
    CHECK(reach.x == doctest::Approx(0.0f));
    CHECK(reach.y == doctest::Approx(0.0f));
}

TEST_CASE("water waves: a wave without steepness is a sine travelling at the speed of deep water")
{
    rendering_engine::water_wave_set waves{};
    waves[0] = {90.0f, 16.0f, 0.5f, 0.0f};
    const float k = math::two_pi / 16.0f;
    const float omega = std::sqrt(9.81f * k);
    for (const float time : {0.0f, 1.25f, 7.5f})
    {
        for (const float y : {-3.0f, 0.0f, 2.5f, 11.0f})
        {
            const float phase = k * y - omega * time;
            const rendering_engine::water_surface_sample sample =
                rendering_engine::water_surface_at(waves, math::vec2{40.0f, y}, time);
            CHECK(sample.height == doctest::Approx(0.5f * std::sin(phase)).epsilon(1e-4));
            // The slope along +Y is k A cos, the normal leaning against it.
            const float slope = k * 0.5f * std::cos(phase);
            CHECK(sample.normal.y == doctest::Approx(-slope / std::sqrt(1.0f + slope * slope)).epsilon(1e-4));
            CHECK(sample.normal.x == doctest::Approx(0.0f));
        }
    }
    // A crest moves on by its phase speed, w / k.
    const float speed = omega / k;
    const float later = rendering_engine::water_surface_at(waves, math::vec2{0.0f, 4.0f + speed * 2.0f}, 2.0f).height;
    CHECK(
        later ==
        doctest::Approx(rendering_engine::water_surface_at(waves, math::vec2{0.0f, 4.0f}, 0.0f).height).epsilon(1e-3));
}

TEST_CASE("water waves: the crests are kept from looping over")
{
    // The shortest wave raised until the crests together would sharpen past the bound.
    rendering_engine::water_wave_set waves = choppy();
    waves[2].amplitude = 0.35f;
    float crest = 0.0f;
    float wanted = 0.0f;
    for (const rendering_engine::water_wave_term& term : rendering_engine::water_wave_terms(waves))
    {
        crest += term.wavenumber * term.horizontal;
    }
    for (const rendering_engine::gerstner_wave& wave : waves)
    {
        wanted += wave.wavelength > 0.0f ? math::two_pi / wave.wavelength * wave.steepness * wave.amplitude : 0.0f;
    }
    REQUIRE(wanted > rendering_engine::water_max_crest);
    CHECK(crest == doctest::Approx(rendering_engine::water_max_crest));

    // A wave turned off adds nothing.
    rendering_engine::water_wave_set off = waves;
    off[1].amplitude = 0.0f;
    off[2].wavelength = 0.0f;
    const auto terms = rendering_engine::water_wave_terms(off);
    CHECK(terms[1].wavenumber == 0.0f);
    CHECK(terms[2].amplitude == 0.0f);
    CHECK(rendering_engine::water_wave_reach(off).y == doctest::Approx(0.6f));
}

TEST_CASE("water waves: the height over a point is that of the moved point landing on it")
{
    const rendering_engine::water_wave_set waves = choppy();
    const math::vec2 reach = rendering_engine::water_wave_reach(waves);
    for (int i = 0; i < 64; ++i)
    {
        const math::vec2 still{-30.0f + 1.7f * static_cast<float>(i), 9.0f - 0.9f * static_cast<float>(i % 13)};
        const float time = 0.37f * static_cast<float>(i);
        const rendering_engine::water_displacement moved = rendering_engine::water_displace(waves, still, time);
        CHECK(std::fabs(moved.offset.x) <= reach.x + 1e-4f);
        CHECK(std::fabs(moved.offset.z) <= reach.y + 1e-4f);
        const math::vec2 landed{still.x + moved.offset.x, still.y + moved.offset.y};
        const rendering_engine::water_surface_sample sample = rendering_engine::water_surface_at(waves, landed, time);
        CHECK(sample.height == doctest::Approx(moved.offset.z).epsilon(1e-3));
        CHECK(sample.normal.x == doctest::Approx(moved.normal.x).epsilon(1e-3));
        CHECK(sample.normal.y == doctest::Approx(moved.normal.y).epsilon(1e-3));
        CHECK(sample.normal.z == doctest::Approx(moved.normal.z).epsilon(1e-3));
        CHECK(math::length(sample.normal) == doctest::Approx(1.0f));
    }
}
