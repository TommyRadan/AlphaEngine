// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <optional>
#include <vector>

#include <core/audio/audio_stream.hpp>
#include <core/audio/wav.hpp>
#include <core/os/os.hpp>
#include <tests/support/test_support.hpp>

namespace
{
    void put_u32(std::vector<std::byte>& out, std::uint32_t value)
    {
        for (int i = 0; i < 4; ++i)
        {
            out.push_back(static_cast<std::byte>((value >> (8 * i)) & 0xffu));
        }
    }

    void put_u16(std::vector<std::byte>& out, std::uint16_t value)
    {
        out.push_back(static_cast<std::byte>(value & 0xffu));
        out.push_back(static_cast<std::byte>(value >> 8));
    }

    void put_tag(std::vector<std::byte>& out, const char* tag)
    {
        for (int i = 0; i < 4; ++i)
        {
            out.push_back(static_cast<std::byte>(tag[i]));
        }
    }

    // A 16-bit PCM WAV of @p frames frames whose frame f holds the sample f
    // (and -f on a second channel), with a LIST chunk before the data, as
    // many encoders write.
    std::vector<std::byte> pcm16_wav(std::uint32_t frames, std::uint16_t channels, std::uint32_t rate)
    {
        std::vector<std::byte> out;
        const std::uint32_t data_bytes = frames * channels * 2u;
        put_tag(out, "RIFF");
        put_u32(out, 4 + 8 + 16 + 8 + 4 + 8 + data_bytes);
        put_tag(out, "WAVE");
        put_tag(out, "fmt ");
        put_u32(out, 16);
        put_u16(out, 1);
        put_u16(out, channels);
        put_u32(out, rate);
        put_u32(out, rate * channels * 2u);
        put_u16(out, static_cast<std::uint16_t>(channels * 2u));
        put_u16(out, 16);
        put_tag(out, "LIST");
        put_u32(out, 4);
        put_tag(out, "INFO");
        put_tag(out, "data");
        put_u32(out, data_bytes);
        for (std::uint32_t f = 0; f < frames; ++f)
        {
            const auto value = static_cast<std::uint16_t>(f % 30000u);
            put_u16(out, value);
            if (channels == 2)
            {
                put_u16(out, static_cast<std::uint16_t>(-static_cast<std::int16_t>(value)));
            }
        }
        return out;
    }

    float sample_of(std::uint64_t frame)
    {
        return static_cast<float>(frame % 30000u) / 32768.0f;
    }
} // namespace

TEST_CASE("wav: the layout names the format and where the samples lie, past chunks it does not know")
{
    const std::vector<std::byte> file = pcm16_wav(100, 2, 22050);
    const std::optional<core::wav_layout> layout = core::read_wav_layout(file.data(), file.size());
    REQUIRE(layout.has_value());
    CHECK(layout->format == 1);
    CHECK(layout->channels == 2);
    CHECK(layout->sample_rate == 22050);
    CHECK(layout->bits_per_sample == 16);
    CHECK(layout->data_offset == 12 + 24 + 12 + 8);
    CHECK(layout->frame_count() == 100);
    CHECK(core::wav_streamable(*layout));

    // The header alone is enough; bytes cut before the data chunk are not.
    CHECK(core::read_wav_layout(file.data(), layout->data_offset).has_value());
    CHECK_FALSE(core::read_wav_layout(file.data(), 40).has_value());
    const std::vector<std::byte> garbage(64, std::byte{7});
    CHECK_FALSE(core::read_wav_layout(garbage.data(), garbage.size()).has_value());

    core::wav_layout eight_bit = *layout;
    eight_bit.bits_per_sample = 8;
    CHECK_FALSE(core::wav_streamable(eight_bit));
}

TEST_CASE("wav: samples convert to stereo floats, a mono sample on both channels")
{
    const std::vector<std::byte> stereo = pcm16_wav(4, 2, 48000);
    const core::wav_layout layout = *core::read_wav_layout(stereo.data(), stereo.size());
    std::vector<float> out(8);
    core::convert_wav_frames(stereo.data() + layout.data_offset, 4, layout, out.data());
    CHECK(out[2] == sample_of(1));
    CHECK(out[3] == -sample_of(1));
    CHECK(out[6] == sample_of(3));

    const std::vector<std::byte> mono = pcm16_wav(4, 1, 48000);
    const core::wav_layout mono_layout = *core::read_wav_layout(mono.data(), mono.size());
    core::convert_wav_frames(mono.data() + mono_layout.data_offset, 4, mono_layout, out.data());
    CHECK(out[4] == sample_of(2));
    CHECK(out[5] == sample_of(2));
}

TEST_CASE("audio stream: the ring holds what the mix has not played, and a looping stream starts the file again")
{
    const tests::temporary_directory directory;
    const std::vector<std::byte> file = pcm16_wav(30000, 1, 48000);
    const std::filesystem::path path = directory.path() / "long.wav";
    REQUIRE(core::os::write_file(path, file.data(), file.size()));
    const core::wav_layout layout = *core::read_wav_layout(file.data(), file.size());

    core::audio_stream stream{path, layout, true, core::audio_stream::chunk_frames * 2};
    stream.prime();
    CHECK(stream.published() == core::audio_stream::chunk_frames);
    stream.pump(nullptr);
    CHECK(stream.published() == core::audio_stream::chunk_frames * 2);
    float left = 0.0f;
    float right = 0.0f;
    REQUIRE(stream.read(5, left, right));
    CHECK(left == sample_of(5));
    CHECK(right == sample_of(5));
    CHECK_FALSE(stream.read(core::audio_stream::chunk_frames * 2, left, right));

    // Played past the first chunk, the ring takes the next: the file's last
    // 6000 frames, then the file again from its start.
    stream.release(core::audio_stream::chunk_frames);
    stream.pump(nullptr);
    CHECK(stream.published() == 30000);
    stream.release(30000 - 1000);
    stream.pump(nullptr);
    REQUIRE(stream.read(30000 + 7, left, right));
    CHECK(left == sample_of(7));
}
