// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file wav.hpp
 * @brief Where a WAV file's samples lie and how they are encoded, read from
 *        its header, and the conversion of a run of them to the mixer's
 *        stereo float frames: what an audio stream reads by range.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>

#include <core/export.hpp>

namespace core
{
    /** @brief The sample format and the data chunk of a WAV file. */
    struct wav_layout
    {
        /** @brief 1 for integer PCM, 3 for IEEE float. */
        std::uint16_t format{0};
        std::uint16_t channels{0};
        std::uint32_t sample_rate{0};
        std::uint16_t bits_per_sample{0};
        /** @brief Where the samples start, from the start of the file. */
        std::uint64_t data_offset{0};
        std::uint64_t data_bytes{0};

        /** @brief The bytes of one frame: a sample per channel. */
        std::uint32_t frame_bytes() const noexcept
        {
            return static_cast<std::uint32_t>(channels) * (bits_per_sample / 8u);
        }

        /** @brief The whole frames the data chunk holds. */
        std::uint64_t frame_count() const noexcept
        {
            return frame_bytes() == 0 ? 0 : data_bytes / frame_bytes();
        }
    };

    /**
     * @brief The layout of the WAV file whose first @p size bytes are
     *        @p bytes, or @c std::nullopt when they are not a RIFF/WAVE
     *        header with a @c fmt chunk followed, within them, by the header
     *        of its @c data chunk. A data chunk whose stated size runs past
     *        the file is taken as it is; the caller knows the file's size.
     */
    ALPHA_API std::optional<wav_layout> read_wav_layout(const std::byte* bytes, std::size_t size);

    /**
     * @brief Whether a stream can convert samples of @p layout to frames of
     *        @p channels channels: 16-bit integer or 32-bit float PCM, mono
     *        or stereo for stereo frames (the default), else of exactly
     *        @p channels channels (an ambisonic file's four).
     */
    ALPHA_API bool wav_streamable(const wav_layout& layout, std::uint32_t channels = 2);

    /**
     * @brief Converts @p frames frames of @p layout's samples at @p data to
     *        float frames of @p channels channels at @p out (in [-1, 1]):
     *        stereo, a mono sample on both channels, or the file's own
     *        channels as they are. @p layout must be @ref wav_streamable for
     *        @p channels.
     */
    ALPHA_API void convert_wav_frames(const std::byte* data,
                                      std::size_t frames,
                                      const wav_layout& layout,
                                      float* out,
                                      std::uint32_t channels = 2) noexcept;
} // namespace core
