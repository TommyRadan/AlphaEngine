// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <core/audio/wav.hpp>

#include <algorithm>
#include <cstring>

namespace core
{
    namespace
    {
        std::uint32_t read_u32(const std::byte* at)
        {
            return static_cast<std::uint32_t>(at[0]) | (static_cast<std::uint32_t>(at[1]) << 8) |
                   (static_cast<std::uint32_t>(at[2]) << 16) | (static_cast<std::uint32_t>(at[3]) << 24);
        }

        std::uint16_t read_u16(const std::byte* at)
        {
            return static_cast<std::uint16_t>(static_cast<std::uint32_t>(at[0]) |
                                              (static_cast<std::uint32_t>(at[1]) << 8));
        }

        bool tag_is(const std::byte* at, const char (&tag)[5])
        {
            return std::memcmp(at, tag, 4) == 0;
        }
    } // namespace

    std::optional<wav_layout> read_wav_layout(const std::byte* bytes, std::size_t size)
    {
        if (bytes == nullptr || size < 12 || !tag_is(bytes, "RIFF") || !tag_is(bytes + 8, "WAVE"))
        {
            return std::nullopt;
        }
        wav_layout layout;
        bool has_format = false;
        std::size_t at = 12;
        while (size - at >= 8)
        {
            const std::byte* chunk = bytes + at;
            const std::uint32_t length = read_u32(chunk + 4);
            if (tag_is(chunk, "fmt "))
            {
                if (length < 16 || size - at - 8 < 16)
                {
                    return std::nullopt;
                }
                layout.format = read_u16(chunk + 8);
                layout.channels = read_u16(chunk + 10);
                layout.sample_rate = read_u32(chunk + 12);
                layout.bits_per_sample = read_u16(chunk + 22);
                // WAVE_FORMAT_EXTENSIBLE names the format in its subformat GUID.
                if (layout.format == 0xFFFE && length >= 40 && size - at - 8 >= 26)
                {
                    layout.format = read_u16(chunk + 8 + 24);
                }
                has_format = true;
            }
            else if (tag_is(chunk, "data"))
            {
                if (!has_format)
                {
                    return std::nullopt;
                }
                layout.data_offset = at + 8;
                layout.data_bytes = length;
                return layout;
            }
            // Chunks are padded to an even length.
            const std::uint64_t next = std::uint64_t{at} + 8 + length + (length & 1u);
            if (next > size)
            {
                return std::nullopt;
            }
            at = static_cast<std::size_t>(next);
        }
        return std::nullopt;
    }

    bool wav_streamable(const wav_layout& layout, std::uint32_t channels)
    {
        const bool pcm16 = layout.format == 1 && layout.bits_per_sample == 16;
        const bool float32 = layout.format == 3 && layout.bits_per_sample == 32;
        const bool count = channels == 2 ? layout.channels == 1 || layout.channels == 2 : layout.channels == channels;
        return (pcm16 || float32) && count && layout.sample_rate > 0;
    }

    void convert_wav_frames(const std::byte* data,
                            std::size_t frames,
                            const wav_layout& layout,
                            float* out,
                            std::uint32_t out_channels) noexcept
    {
        const std::size_t channels = layout.channels;
        if (out_channels != 2)
        {
            // The file's own channels, as they are.
            const std::size_t copied = std::min<std::size_t>(channels, out_channels);
            for (std::size_t frame = 0; frame < frames; ++frame)
            {
                for (std::size_t channel = 0; channel < out_channels; ++channel)
                {
                    float sample = 0.0f;
                    if (channel < copied)
                    {
                        const std::byte* at = data + (frame * channels + channel) * (layout.bits_per_sample / 8u);
                        if (layout.format == 3)
                        {
                            std::memcpy(&sample, at, sizeof(float));
                        }
                        else
                        {
                            sample = static_cast<float>(static_cast<std::int16_t>(read_u16(at))) / 32768.0f;
                        }
                    }
                    out[frame * out_channels + channel] = sample;
                }
            }
            return;
        }
        // wav_streamable admits one or two channels; bounding the loop by the
        // array as well lets the compiler see that the writes stay inside it.
        const std::size_t read = std::min<std::size_t>(channels, 2);
        for (std::size_t frame = 0; frame < frames; ++frame)
        {
            float samples[2] = {0.0f, 0.0f};
            for (std::size_t channel = 0; channel < read; ++channel)
            {
                const std::byte* at = data + (frame * channels + channel) * (layout.bits_per_sample / 8u);
                if (layout.format == 3)
                {
                    std::memcpy(&samples[channel], at, sizeof(float));
                }
                else
                {
                    samples[channel] = static_cast<float>(static_cast<std::int16_t>(read_u16(at))) / 32768.0f;
                }
            }
            out[frame * 2 + 0] = samples[0];
            out[frame * 2 + 1] = channels == 1 ? samples[0] : samples[1];
        }
    }
} // namespace core
