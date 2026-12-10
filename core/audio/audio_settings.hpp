// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file audio_settings.hpp
 * @brief The `audio` settings section: the volume of each of the mixer's
 *        built-in buses and how it places a spatial voice, which the engine
 *        applies to @ref core::audio as it starts and a game writes back to
 *        the user's settings file.
 */

#pragma once

#include <nlohmann/json.hpp>

#include <core/audio/audio_hrtf.hpp>
#include <core/audio/audio_speakers.hpp>
#include <core/export.hpp>

namespace core
{
    struct audio;
    class settings_registry;

    /**
     * @brief The volume of each built-in bus (@c audio_buses), a linear gain
     *        from 0 to 4 (1 leaves the bus as it is): `audio.master_volume`,
     *        `audio.music_volume`, `audio.effects_volume`,
     *        `audio.voice_volume` and `audio.ui_volume` in `settings.json`,
     *        `ALPHAENGINE_AUDIO_<BUS>_VOLUME` and `--audio-<bus>-volume`; and
     *        how the mix places a spatial voice, `audio.spatialization`
     *        (`panning` or `hrtf`), `ALPHAENGINE_AUDIO_SPATIALIZATION` and
     *        `--audio-spatialization`; and how many voices are real at once,
     *        `audio.max_voices` (1 to @c audio::k_max_voices),
     *        `ALPHAENGINE_AUDIO_MAX_VOICES` and `--audio-max-voices`; and the
     *        world's Doppler (@c audio_doppler), `audio.speed_of_sound` in
     *        metres a second and `audio.doppler_scale` (0 for none),
     *        `ALPHAENGINE_AUDIO_SPEED_OF_SOUND`, `--audio-speed-of-sound`,
     *        `ALPHAENGINE_AUDIO_DOPPLER_SCALE` and `--audio-doppler-scale`.
     */
    struct audio_settings
    {
        float master_volume{1.0f};
        float music_volume{1.0f};
        float effects_volume{1.0f};
        float voice_volume{1.0f};
        float ui_volume{1.0f};
        /**
         * @brief Stereo panning (the default), or binaural rendering through
         *        the head model, for headphones (@ref audio_spatialization).
         */
        audio_spatialization spatialization{audio_spatialization::panning};
        /** @brief The most voices the mix plays at once; the rest are virtual (@c audio::set_max_voices). */
        unsigned int max_voices{32};
        /**
         * @brief The speakers the mix plays to, `audio.speakers`
         *        (`ALPHAENGINE_AUDIO_SPEAKERS`, `--audio-speakers`): stereo, the
         *        default, headphones (through the head model), quad, 5.1 or
         *        7.1 (@c audio::set_speakers).
         */
        audio_speakers speakers{audio_speakers::stereo};
        /** @brief The speed of sound, in metres a second, Doppler shifts by (@c audio::set_doppler). */
        float speed_of_sound{343.0f};
        /** @brief How strongly every voice's velocity counts for Doppler: 0 for none, 1 as in air. */
        float doppler_scale{1.0f};
    };

    /** @brief Registers @ref audio_settings as the `audio` section of @p registry, backed by @p out. */
    ALPHA_API void register_settings(settings_registry& registry, audio_settings& out);

    /**
     * @brief Sets the built-in buses of @p mixer to the volumes @p settings holds, its spatialization, its voices and
     *        its Doppler.
     */
    ALPHA_API void apply_settings(audio& mixer, const audio_settings& settings);

    /** @brief The volumes the built-in buses of @p mixer have now, its spatialization, its voices and its Doppler. */
    ALPHA_API audio_settings capture_settings(const audio& mixer);

    /** @brief @p settings as the `audio` object of `settings.json` holds them. */
    ALPHA_API nlohmann::json to_json(const audio_settings& settings);
} // namespace core
