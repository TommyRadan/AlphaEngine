// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file water_waves.hpp
 * @brief The waves of a water surface, as the water material's vertex and
 *        fragment stages move and light it and as the CPU asks where it
 *        is: a sum of Gerstner waves, with no device.
 *
 * Each wave (@ref gerstner_wave) runs along a direction @c D in the world's
 * XY plane with wavenumber @c k = 2 pi / wavelength, at the angular
 * frequency of deep water, @c w = sqrt(g k). A point @c p of the still
 * surface moves, at time @c t, to
 *
 *     p + sum h D cos(k D.p - w t),   height sum A sin(k D.p - w t)
 *
 * where @c A is the wave's amplitude and @c h its horizontal amplitude,
 * its steepness times @c A: the crests sharpen and the troughs widen as
 * @c h grows, a trochoid at steepness 1. The surface stays a surface,
 * with no crest looping over itself, while the sum of @c k h stays below
 * 1, which @ref water_wave_terms keeps it to (@ref water_max_crest).
 *
 * The material reads the same terms (water_material.hpp) and the
 * clock the renderer hands every frame (the per-frame block's time), so a
 * query here (@ref water_surface_at) at that time finds the surface the
 * frame draws, but for the waves too short for the grid it is drawn on,
 * which shade it without moving it.
 */

#pragma once

#include <array>
#include <cstdint>

#include <core/export.hpp>
#include <core/math/vec2.hpp>
#include <core/math/vec3.hpp>

namespace rendering_engine
{
    /** @brief The waves a water surface sums, at most: one per parameter of the water material. */
    inline constexpr uint32_t water_max_waves = 4;

    /** @brief The gravity the waves' speeds come from, in metres per second squared. */
    inline constexpr float water_gravity = 9.81f;

    /**
     * @brief The most the waves' crests may sharpen together: the bound on
     *        the sum of @c k h over the waves, under 1 so no crest loops
     *        over itself.
     */
    inline constexpr float water_max_crest = 0.9f;

    /** @brief One Gerstner wave of a water surface (see the file comment). */
    struct gerstner_wave
    {
        /** @brief The way it travels, in degrees from +X towards +Y. */
        float direction{0.0f};

        /** @brief The distance between its crests, in metres; at most 0 turns it off. */
        float wavelength{10.0f};

        /** @brief The height of its crests above the still surface, in metres; at most 0 turns it off. */
        float amplitude{0.0f};

        /** @brief How sharp its crests are, from 0 (a sine) to 1 (a trochoid): its horizontal amplitude over @ref
         * amplitude. */
        float steepness{0.5f};

        friend bool operator==(const gerstner_wave&, const gerstner_wave&) = default;
    };

    /** @brief The waves of a water surface; a wave turned off adds nothing. */
    using water_wave_set = std::array<gerstner_wave, water_max_waves>;

    /** @brief One wave as the surface sums it, with its steepness kept to @ref water_max_crest. */
    struct water_wave_term
    {
        /** @brief The unit way it travels, in the world's XY plane. */
        core::math::vec2 direction{1.0f, 0.0f};

        /** @brief Its wavenumber, 2 pi over its wavelength; 0 for a wave turned off. */
        float wavenumber{0.0f};

        /** @brief Its angular frequency, sqrt(g k). */
        float angular_frequency{0.0f};

        /** @brief Its amplitude, 0 for a wave turned off. */
        float amplitude{0.0f};

        /** @brief Its horizontal amplitude, its steepness times its amplitude, scaled down with the others' when
         * their crests together would pass @ref water_max_crest. */
        float horizontal{0.0f};
    };

    /** @brief The terms the surface sums for @p waves (see @ref water_wave_term). */
    ALPHA_API std::array<water_wave_term, water_max_waves> water_wave_terms(const water_wave_set& waves);

    /** @brief How far a point of the still surface moves, and the surface's normal there. */
    struct water_displacement
    {
        /** @brief The offset of the point, in XY along the waves and in Z up. */
        core::math::vec3 offset{};

        /** @brief The unit normal of the moved surface at the point. */
        core::math::vec3 normal{0.0f, 0.0f, 1.0f};
    };

    /**
     * @brief Where the waves move the point @p position (world XY) of the
     *        still surface at @p time seconds, and the moved surface's
     *        normal there: what the water material's vertex stage does to
     *        each vertex.
     */
    ALPHA_API water_displacement water_displace(const water_wave_set& waves,
                                                const core::math::vec2& position,
                                                float time);

    /** @brief The surface over a point of the world. */
    struct water_surface_sample
    {
        /** @brief The surface's height over the still surface, in metres. */
        float height{0.0f};

        /** @brief The surface's unit normal. */
        core::math::vec3 normal{0.0f, 0.0f, 1.0f};
    };

    /**
     * @brief The surface over the world point @p position (XY) at @p time
     *        seconds: the height and normal of the moved point that lands
     *        on it, found by Newton's method on the waves' horizontal
     *        offset, which a few steps take to well under a millimetre.
     */
    ALPHA_API water_surface_sample water_surface_at(const water_wave_set& waves,
                                                    const core::math::vec2& position,
                                                    float time);

    /** @brief How far the waves move a point at most: the sums of their horizontal amplitudes (x) and their
     * amplitudes (y). */
    ALPHA_API core::math::vec2 water_wave_reach(const water_wave_set& waves);
} // namespace rendering_engine
