// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file audio_spatial.hpp
 * @brief How a spatial voice sounds beyond its distance curve: Doppler from
 *        the source's and the listener's velocities, directivity in a cone
 *        around the source's facing, spread from the source's size and the
 *        air's absorption of high frequencies by distance, as plain
 *        functions the mix and the main thread share.
 *
 * Each gives a gain and, where it filters, a low-pass cutoff in Hz; the mix
 * multiplies the gains into the voice's and takes the lowest cutoff of its
 * occlusion, its cone and the air for its one-pole filter
 * (@c core::audio, which eases both across its blocks).
 */

#pragma once

#include <core/audio/audio_attenuation.hpp>
#include <core/export.hpp>
#include <core/math/vec3.hpp>

namespace core
{
    /** @brief The low-pass cutoff, in Hz, at and above which a filter is open (@c audio::k_open_cutoff). */
    inline constexpr float k_audio_open_cutoff = 20000.0f;

    /** @brief The lowest and the highest playback-rate ratio Doppler gives a voice. */
    inline constexpr float k_min_doppler_ratio = 0.5f;
    inline constexpr float k_max_doppler_ratio = 2.0f;

    /**
     * @brief The world's Doppler: the speed of sound, in metres a second, and
     *        how strongly every voice's velocity counts (0: no Doppler; the
     *        @c audio settings' @c speed_of_sound and @c doppler_scale).
     */
    struct audio_doppler
    {
        float speed_of_sound{343.0f};
        float scale{1.0f};
    };

    /**
     * @brief A source's directivity: full gain within the inner cone around its
     *        facing, @c outer_gain and a low-pass at @c outer_cutoff beyond the
     *        outer cone, both eased between. The angles are the cones' full
     *        widths in radians, up to two pi (sound all around, the default).
     */
    struct audio_cone
    {
        float inner_angle{6.28318530718f};
        float outer_angle{6.28318530718f};
        float outer_gain{1.0f};
        float outer_cutoff{k_audio_open_cutoff};
    };

    /**
     * @brief The air's absorption of high frequencies: the low-pass cutoff
     *        falls from open towards @c cutoff as @c curve falls from 1 to 0
     *        over distance (its distances, shape and points, as a distance
     *        attenuation's), evenly in octaves. Open at every distance by
     *        default.
     */
    struct audio_air_absorption
    {
        float cutoff{k_audio_open_cutoff};
        audio_attenuation curve{};
    };

    /**
     * @brief How a spatial voice is shaped besides its distance curve: its
     *        Doppler factor (0, the default: none; 1 as in air), directivity,
     *        spread radius in metres (0: a point) and air absorption. Each is
     *        off until set, so a voice sounds as it would without them.
     */
    struct audio_spatial_shape
    {
        float doppler{0.0f};
        audio_cone cone{};
        float spread{0.0f};
        audio_air_absorption air{};
    };

    /** @brief A gain and a low-pass cutoff in Hz. */
    struct audio_filtering
    {
        float gain{1.0f};
        float cutoff{k_audio_open_cutoff};
    };

    /**
     * @brief The playback-rate ratio Doppler gives a source at
     *        @p source_position moving at @p source_velocity, heard by a
     *        listener at @p listener_position moving at
     *        @p listener_velocity: (c - v_l) / (c - v_s), where v_s and v_l
     *        are the source's and the listener's speeds along the line from
     *        the source to the listener, scaled by the source's @p factor and
     *        the world's scale, each held under nine tenths of the speed of
     *        sound, and the ratio clamped to @ref k_min_doppler_ratio and
     *        @ref k_max_doppler_ratio. 1 for no Doppler or the two in one
     *        place.
     */
    ALPHA_API float doppler_ratio(const core::math::vec3& source_position,
                                  const core::math::vec3& source_velocity,
                                  const core::math::vec3& listener_position,
                                  const core::math::vec3& listener_velocity,
                                  float factor,
                                  const audio_doppler& doppler) noexcept;

    /**
     * @brief What @p cone gives a listener in the direction @p to_listener
     *        (a unit vector from the source) of a source facing @p facing
     *        (a unit vector; zero for no facing, full gain): full within half
     *        the inner angle of the facing, the outer gain and cutoff beyond
     *        half the outer angle, and between them the gain linearly and the
     *        cutoff evenly in octaves.
     */
    ALPHA_API audio_filtering cone_filtering(const audio_cone& cone,
                                             const core::math::vec3& facing,
                                             const core::math::vec3& to_listener) noexcept;

    /**
     * @brief How wide a source of @p radius metres sounds from @p distance:
     *        0 for a point (a radius of 0), the share of the listener's half
     *        circle the source's sphere covers outside it (2 asin(r / d) / pi)
     *        and 1, all around, inside it.
     */
    ALPHA_API float spread_width(float radius, float distance) noexcept;

    /** @brief The low-pass cutoff in Hz @p air gives at @p distance. */
    ALPHA_API float air_cutoff(const audio_air_absorption& air, float distance) noexcept;
} // namespace core
