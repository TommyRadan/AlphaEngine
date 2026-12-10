// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file audio_encode.hpp
 * @brief The cook step's audio: a sound file decoded to float samples, a
 *        resampler, and encoders that write those samples as Ogg Vorbis or
 *        Ogg Opus, which the engine's mixer decodes and streams
 *        (core/audio/ogg_audio.hpp).
 *
 * Built only with the engine's audio (ALPHAENGINE_WITH_AUDIO), on libogg,
 * libvorbis (vorbisenc) and libopus. The encoders write the same bytes for
 * the same samples and settings, so a cook is reproducible.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace assets
{
    /** @brief Interleaved float samples in [-1, 1], one or two channels. */
    struct pcm_audio
    {
        std::vector<float> samples;
        std::uint32_t channels{0};
        std::uint32_t sample_rate{0};

        /** @brief The frames @c samples holds: a sample per channel each. */
        std::size_t frames() const noexcept
        {
            return channels == 0 ? 0 : samples.size() / channels;
        }
    };

    /**
     * @brief Decodes a whole sound file: a WAV file of 8-, 16-, 24- or 32-bit
     *        integer or 32- or 64-bit float samples, or an Ogg Vorbis or Opus
     *        file, mono or stereo, at its own rate.
     * @param error Receives a one-line reason on failure.
     */
    std::optional<pcm_audio> decode_audio(const std::vector<std::byte>& bytes, std::string& error);

    /**
     * @brief @p audio at @p sample_rate, through a windowed-sinc filter that
     *        also removes what lies above the lower rate's Nyquist frequency.
     *        @p audio itself when the rates match.
     * @param loop Whether @p audio plays as a loop: the filter takes the
     *        samples past either end from the other, so the seam stays as
     *        smooth as the audio across it. Otherwise it leaves them out and
     *        weighs the samples it has to a sum of 1, so the ends keep their
     *        level.
     */
    pcm_audio resample_audio(const pcm_audio& audio, std::uint32_t sample_rate, bool loop = false);

    /**
     * @brief Encodes @p audio, of one to eight channels (an ambisonic
     *        field's four kept in their order), as Ogg Vorbis at its own
     *        rate, with variable bitrate @p quality (libvorbis's scale, -0.1
     *        to 1: 0.4 is about 128 kbit/s for stereo at 44.1 kHz).
     * @param error Receives a one-line reason when nothing is written.
     * @return The file's bytes; empty on failure.
     */
    std::vector<std::byte> encode_ogg_vorbis(const pcm_audio& audio, float quality, std::string& error);

    /**
     * @brief Encodes @p audio as Ogg Opus at @p bitrate bits per second,
     *        resampled to 48 kHz first (Opus's rate; as a loop with @p loop,
     *        see @ref resample_audio), in 20 ms frames, with
     *        the encoder's look-ahead as its pre-skip and the last page's
     *        granule position trimming the end, so it decodes to exactly the
     *        frames given (at 48 kHz).
     * @param error Receives a one-line reason when nothing is written.
     * @return The file's bytes; empty on failure.
     */
    std::vector<std::byte>
    encode_ogg_opus(const pcm_audio& audio, std::uint32_t bitrate, bool loop, std::string& error);
} // namespace assets
