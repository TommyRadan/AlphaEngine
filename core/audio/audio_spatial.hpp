// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file audio_spatial.hpp
 * @brief How a spatial voice sounds beyond its distance curve: the Doppler
 *        shift of its motion relative to the listener, its directivity
 *        (cones around its forward axis), its spread (a source of a size
 *        the listener can stand inside) and the air's absorption of its
 *        highs with distance.
 *
 * The functions here are what @ref core::audio's mix evaluates per block,
 * with no state of their own, so a test or a tool reads the same numbers.
 */

#pragma once

#include <core/audio/audio_attenuation.hpp>
#include <core/export.hpp>
#include <core/math/vec3.hpp>

namespace core
{
    /** @brief The speed of sound in air at 20 °C, in metres a second. */
    inline constexpr float k_default_speed_of_sound = 343.0f;

    /** @brief The lowest and highest playback rate the Doppler shift gives a voice. */
    inline constexpr float k_min_doppler_rate = 0.25f;
    inline constexpr float k_max_doppler_rate = 4.0f;

    /**
     * @brief The mix's Doppler settings (@c audio::set_doppler): the speed of
     *        sound the shift is measured against and a scale on every
     *        voice's shift, 0 turning it off, above 1 exaggerating it.
     */
    struct audio_doppler
    {
        float speed_of_sound{k_default_speed_of_sound};
        float scale{1.0f};
    };

    /**
     * @brief A voice's directivity: full gain inside the cone of
     *        @ref inner_angle around its forward axis, @ref outer_gain and a
     *        low-pass at @ref outer_cutoff outside the cone of
     *        @ref outer_angle, and between the two a blend, the gain in
     *        linear terms and the cutoff evenly in octaves. Angles are the
     *        cones' full apertures in degrees; 360 makes a voice that
     *        sounds the same in every direction, the default.
     */
    struct audio_cone
    {
        float inner_angle{360.0f};
        float outer_angle{360.0f};
        float outer_gain{1.0f};
        float outer_cutoff{20000.0f};
    };

    /**
     * @brief The air's absorption of a voice's highs: while @ref enabled, the
     *        voice is low-passed by distance, open where @ref curve gives
     *        full gain and at @ref cutoff where it gives none, the cutoff
     *        falling evenly in octaves as the curve's gain falls. The
     *        low-pass is the occlusion's (@c audio::set_occlusion); the
     *        lowest cutoff of the two wins.
     */
    struct audio_air_absorption
    {
        bool enabled{false};
        audio_attenuation curve{audio_distance_curve::linear, 10.0f, 200.0f};
        float cutoff{2000.0f};
    };

    /**
     * @brief How a spatial voice sounds beyond its distance curve (an
     *        @c audio_play_params's @c emitter, @c audio::set_emitter).
     */
    struct audio_emitter
    {
        /** @brief The voice's own Doppler factor, times the mix's scale; 0 for none. */
        float doppler{1.0f};
        audio_cone cone{};
        /**
         * @brief The radius, in metres, of the sound's source: at its edge the
         *        voice is a point; towards its centre it widens to all around
         *        the listener, its pan (or its direction through the head
         *        model) narrowing to the middle. 0 is a point everywhere.
         */
        float spread{0.0f};
        audio_air_absorption air{};
    };

    /**
     * @brief @p emitter made usable: no negative Doppler factor or spread, the
     *        angles within 0 to 360 (an outer cone narrower than the inner
     *        one counts as the inner one), the outer gain within 0 to 1, the cutoffs within 10 Hz
     *        to 20 kHz, the air's curve sanitised, and no non-finite value.
     */
    ALPHA_API audio_emitter sanitize(const audio_emitter& emitter) noexcept;

    /**
     * @brief The playback rate the Doppler shift gives a voice at
     *        @p source_position moving at @p source_velocity, heard from
     *        @p listener_position moving at @p listener_velocity: the
     *        speed of sound plus the listener's speed towards the source,
     *        over the speed of sound less the source's speed towards the
     *        listener, each speed times @p factor and @p doppler's scale and
     *        held below the speed of sound, the rate clamped to
     *        @ref k_min_doppler_rate and @ref k_max_doppler_rate. 1 for a
     *        source at the listener or with no shift.
     */
    ALPHA_API float doppler_rate(const core::math::vec3& source_position,
                                 const core::math::vec3& source_velocity,
                                 const core::math::vec3& listener_position,
                                 const core::math::vec3& listener_velocity,
                                 float factor,
                                 const audio_doppler& doppler) noexcept;

    /**
     * @brief How far outside @p cone the listener lies: 0 inside its inner
     *        cone, 1 outside its outer one, linear in angle between, for a
     *        voice facing @p forward and a listener in the direction
     *        @p to_listener from it (either of any length; 0 for one too
     *        short to have a direction).
     */
    ALPHA_API float
    cone_amount(const audio_cone& cone, const core::math::vec3& forward, const core::math::vec3& to_listener) noexcept;

    /** @brief The gain @p cone gives a listener @p amount (@ref cone_amount) outside it. */
    ALPHA_API float cone_gain(const audio_cone& cone, float amount) noexcept;

    /** @brief The low-pass cutoff @p cone gives a listener @p amount (@ref cone_amount) outside it. */
    ALPHA_API float cone_cutoff(const audio_cone& cone, float amount) noexcept;

    /**
     * @brief How much a voice of spread @p radius is all around a listener
     *        at @p distance from it: 1 at its centre, 0 at and past its
     *        edge, linear between; 0 for a point source.
     */
    ALPHA_API float spread_amount(float radius, float distance) noexcept;

    /** @brief The low-pass cutoff @p air gives a voice at @p distance; 20 kHz (open) while it is off. */
    ALPHA_API float air_absorption_cutoff(const audio_air_absorption& air, float distance) noexcept;
} // namespace core
