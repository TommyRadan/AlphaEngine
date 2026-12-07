// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/water/water_waves.hpp>

#include <cmath>

#include <core/math/constants.hpp>

namespace
{
    namespace math = core::math;

    // What the terms add up to at a point of the still surface: the
    // horizontal offset, the height, and the sums the normal and the
    // offset's derivatives are built from.
    struct wave_sums
    {
        math::vec2 offset{};
        float height{0.0f};
        // Sum of D k A cos: minus the slope of the height.
        math::vec2 slope{};
        // Sum of k h sin: how much the offset gathers the surface.
        float gather{0.0f};
        // Sum of k h sin D D^T, the offset's derivative, as xx, xy, yy.
        float dxx{0.0f};
        float dxy{0.0f};
        float dyy{0.0f};
    };

    wave_sums sum_waves(const std::array<rendering_engine::water_wave_term, rendering_engine::water_max_waves>& terms,
                        const math::vec2& position,
                        float time)
    {
        wave_sums sums;
        for (const rendering_engine::water_wave_term& term : terms)
        {
            if (term.wavenumber <= 0.0f)
            {
                continue;
            }
            const float phase = term.wavenumber * math::dot(term.direction, position) - term.angular_frequency * time;
            const float c = std::cos(phase);
            const float s = std::sin(phase);
            sums.offset = sums.offset + term.direction * (term.horizontal * c);
            sums.height += term.amplitude * s;
            sums.slope = sums.slope + term.direction * (term.wavenumber * term.amplitude * c);
            const float gather = term.wavenumber * term.horizontal * s;
            sums.gather += gather;
            sums.dxx += gather * term.direction.x * term.direction.x;
            sums.dxy += gather * term.direction.x * term.direction.y;
            sums.dyy += gather * term.direction.y * term.direction.y;
        }
        return sums;
    }

    math::vec3 normal_of(const wave_sums& sums)
    {
        return math::normalize(math::vec3{-sums.slope.x, -sums.slope.y, 1.0f - sums.gather});
    }
} // namespace

std::array<rendering_engine::water_wave_term, rendering_engine::water_max_waves>
rendering_engine::water_wave_terms(const water_wave_set& waves)
{
    std::array<water_wave_term, water_max_waves> terms{};
    float crest = 0.0f;
    for (uint32_t i = 0; i < water_max_waves; ++i)
    {
        const gerstner_wave& wave = waves[i];
        if (!(wave.wavelength > 0.0f) || !(wave.amplitude > 0.0f))
        {
            continue;
        }
        const float radians = wave.direction * (math::pi / 180.0f);
        water_wave_term& term = terms[i];
        term.direction = math::vec2{std::cos(radians), std::sin(radians)};
        term.wavenumber = math::two_pi / wave.wavelength;
        term.angular_frequency = std::sqrt(water_gravity * term.wavenumber);
        term.amplitude = wave.amplitude;
        term.horizontal = std::fmax(0.0f, std::fmin(wave.steepness, 1.0f)) * wave.amplitude;
        crest += term.wavenumber * term.horizontal;
    }
    if (crest > water_max_crest)
    {
        const float scale = water_max_crest / crest;
        for (water_wave_term& term : terms)
        {
            term.horizontal *= scale;
        }
    }
    return terms;
}

rendering_engine::water_displacement
rendering_engine::water_displace(const water_wave_set& waves, const core::math::vec2& position, float time)
{
    const wave_sums sums = sum_waves(water_wave_terms(waves), position, time);
    water_displacement result;
    result.offset = math::vec3{sums.offset.x, sums.offset.y, sums.height};
    result.normal = normal_of(sums);
    return result;
}

rendering_engine::water_surface_sample
rendering_engine::water_surface_at(const water_wave_set& waves, const core::math::vec2& position, float time)
{
    const std::array<water_wave_term, water_max_waves> terms = water_wave_terms(waves);
    // The point of the still surface the waves move onto position: the
    // root of p + offset(p) - position. The offset's derivative is
    // -sum k h sin D D^T, so the step's matrix is I minus that sum, whose
    // determinant the crest bound keeps above (1 - 0.9)^2.
    math::vec2 point = position;
    wave_sums sums = sum_waves(terms, point, time);
    constexpr int max_steps = 8;
    constexpr float tolerance = 1e-5f;
    for (int step = 0; step < max_steps; ++step)
    {
        const math::vec2 miss = point + sums.offset - position;
        if (math::dot(miss, miss) < tolerance * tolerance)
        {
            break;
        }
        const float a = 1.0f - sums.dxx;
        const float b = -sums.dxy;
        const float d = 1.0f - sums.dyy;
        const float determinant = a * d - b * b;
        if (!(std::fabs(determinant) > 1e-6f))
        {
            break;
        }
        point = point - math::vec2{(d * miss.x - b * miss.y) / determinant, (a * miss.y - b * miss.x) / determinant};
        sums = sum_waves(terms, point, time);
    }
    water_surface_sample sample;
    sample.height = sums.height;
    sample.normal = normal_of(sums);
    return sample;
}

core::math::vec2 rendering_engine::water_wave_reach(const water_wave_set& waves)
{
    math::vec2 reach{};
    for (const water_wave_term& term : water_wave_terms(waves))
    {
        reach.x += term.horizontal;
        reach.y += term.amplitude;
    }
    return reach;
}
