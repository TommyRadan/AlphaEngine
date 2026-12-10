// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file audio_clip.hpp
 * @brief Decoded, mixer-ready PCM audio produced by @ref core::audio::load_clip.
 */

#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include <core/audio/ogg_audio.hpp>
#include <core/audio/wav.hpp>
#include <core/memory_tracking.hpp>

namespace core
{
    /**
     * @brief How a clip is to be read, as its import settings say
     *        (@c audio::set_clip_settings_resolver): whether it is a
     *        first-order ambisonic sound field (`"ambisonic": true` in an
     *        audio asset's meta), whose four channels are kept.
     */
    struct audio_clip_settings
    {
        bool ambisonic{false};
    };

    /**
     * @brief One decoded sound, cached and shared like @c texture_asset /
     *        @c mesh_asset.
     *
     * Holds interleaved 32-bit float samples already converted to the
     * mixer's stereo float format (@ref audio::k_mixer_channels channels)
     * at @ref sample_rate: a WAV file is converted to
     * @ref audio::k_mixer_sample_rate once in @ref audio::load_clip, an Ogg
     * Vorbis or Opus file keeps its own rate, which the mix resamples from,
     * so mixing a voice is a plain gain-scaled, pitch-resampled read with
     * no per-block conversion. The
     * samples are never written after the clip is built, so the mix reads
     * them on the audio device's thread without a lock.
     *
     * Unlike @c texture_asset this owns no device resource — it is host
     * memory decoded up front — so there is nothing to release beyond the
     * vector itself, and a clip stays valid even if the audio device that
     * decoded it later closes.
     */
    struct audio_clip
    {
        std::vector<float> samples;   // interleaved, channels floats per frame
        std::uint32_t frame_count{0}; // samples.size() / channels
        // The floats a frame of @c samples (or of a streamed clip's ring)
        // holds: 2 (stereo), or 4 for an ambisonic clip (@c ambisonic).
        std::uint32_t channels{2};
        // A first-order ambisonic sound field, AmbiX (W, Y, Z, X in ACN
        // order, SN3D), which the mix turns with the listener and decodes to
        // the speakers rather than places (@c audio_clip_settings).
        bool ambisonic{false};
        // The rate of @c samples (or of a streamed clip's file), which the mix
        // resamples to its own.
        std::uint32_t sample_rate{48000};
        // The channels of the file the clip was decoded from: 1 for a mono
        // source, whose frames hold the same sample on both channels, and 2
        // for a stereo one (or one of more channels, mixed down). Only a mono
        // clip is rendered through the head model (audio_spatialization::hrtf).
        std::uint32_t source_channels{2};

        // The VFS canonical identity (@c vfs::canonical_key) of the file
        // @ref audio::load_clip decoded it from, or empty for a clip built
        // in memory. A scene file names the clip's file through it.
        std::string key;

        // The bytes of @c samples, charged to the audio tag of core::memory
        // while the clip lives. @ref audio::load_clip sets it; a clip built
        // in memory is counted only if its builder sets it too.
        memory::tracked_block accounted;

        /**
         * @brief Where a streamed clip's samples lie (see @ref stream): a WAV
         *        file's data chunk (@c layout), or an Ogg file (@c ogg, with
         *        the file's size) its decoder reads from the start.
         */
        struct stream_source
        {
            std::filesystem::path path;
            wav_layout layout;
            std::optional<ogg_audio_info> ogg;
            std::uint64_t file_bytes{0};
        };

        /**
         * @brief For a long clip, @ref audio::load_clip leaves @c samples
         *        empty and sets this: each voice playing the clip streams its
         *        samples from the file (@ref audio_stream), and
         *        @c frame_count counts the file's frames at its own rate.
         */
        std::optional<stream_source> stream;
    };
} // namespace core
