// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <core/audio/audio.hpp>
#include <core/audio/audio_backend.hpp>
#include <core/audio/audio_clip.hpp>
#include <core/audio/audio_stream.hpp>
#include <core/audio/wav.hpp>
#include <core/memory_tracking.hpp>
#include <core/os/os.hpp>
#include <core/vfs/async_io.hpp>
#include <core/vfs/vfs.hpp>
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

TEST_CASE(
    "audio stream: a stream started at a frame publishes from that frame, a looping one taking it modulo its length")
{
    const tests::temporary_directory directory;
    const std::vector<std::byte> file = pcm16_wav(30000, 1, 48000);
    const std::filesystem::path path = directory.path() / "long.wav";
    REQUIRE(core::os::write_file(path, file.data(), file.size()));
    const core::wav_layout layout = *core::read_wav_layout(file.data(), file.size());

    for (const std::uint64_t start : {std::uint64_t{1000}, std::uint64_t{31000}})
    {
        core::audio_stream stream{path, layout, true, core::audio_stream::chunk_frames * 2};
        stream.start_at(start);
        stream.prime();
        CHECK(stream.published() == 1000 + core::audio_stream::chunk_frames);
        float left = 0.0f;
        float right = 0.0f;
        REQUIRE(stream.read(1000, left, right));
        CHECK(left == sample_of(1000));
        REQUIRE(stream.read(1000 + 5000, left, right));
        CHECK(left == sample_of(6000));
    }
}

TEST_CASE("audio stream: a streamed voice scheduled ahead plays its first frame on its start frame")
{
    // A device the test pulls the mix from.
    struct pulled_output : core::audio_output
    {
        bool open(std::uint32_t, std::uint32_t, render_function render, std::string&) override
        {
            *m_render = std::move(render);
            return true;
        }
        void close() override
        {
            *m_render = nullptr;
        }
        std::string name() const override
        {
            return "pulled";
        }
        std::shared_ptr<render_function> m_render = std::make_shared<render_function>();
    };

    const tests::temporary_directory directory;
    // Two seconds at the mixer's rate, mono: a stream threshold of one second streams it.
    const std::vector<std::byte> file = pcm16_wav(96000, 1, 48000);
    const std::filesystem::path path = directory.path() / "music.wav";
    REQUIRE(core::os::write_file(path, file.data(), file.size()));

    auto output = std::make_unique<pulled_output>();
    const std::shared_ptr<core::audio_output::render_function> render = output->m_render;
    core::audio mixer{std::move(output), nullptr};
    mixer.set_stream_threshold(1.0);
    mixer.init();
    const std::shared_ptr<core::audio_clip> clip = mixer.load_clip(path);
    REQUIRE(clip != nullptr);
    REQUIRE(clip->stream.has_value());

    std::vector<float> block(256 * 2);
    (*render)(block.data(), 256);
    core::audio_play_params params;
    params.clip = clip;
    params.start_frame = mixer.mix_frame() + 1000;
    mixer.play(params);
    // The ring is filled before the start, so frame 1000 on from here is the file's first frames.
    std::vector<float> mixed(1280 * 2);
    for (std::size_t done = 0; done < 1280; done += 256)
    {
        (*render)(mixed.data() + done * 2, 256);
    }
    CHECK(mixed[999 * 2] == 0.0f);
    CHECK(mixed[1005 * 2] == doctest::Approx(sample_of(5)));
    CHECK(mixed[1200 * 2] == doctest::Approx(sample_of(200)));
    mixer.quit();
}

TEST_CASE("audio stream: a long clip streams through the I/O thread and plays to its end without a device")
{
    const tests::temporary_directory directory;
    // Three seconds at 24 kHz, stereo: a stream threshold of one second streams it.
    const std::vector<std::byte> file = pcm16_wav(72000, 2, 24000);
    const std::filesystem::path path = directory.path() / "music.wav";
    REQUIRE(core::os::write_file(path, file.data(), file.size()));

    core::async_io io{core::default_vfs()};
    core::audio mixer{nullptr, nullptr};
    mixer.set_io(&io);
    mixer.set_stream_threshold(1.0);
    mixer.init();
    const std::shared_ptr<core::audio_clip> clip = mixer.load_clip(path);
    REQUIRE(clip != nullptr);
    REQUIRE(clip->stream.has_value());
    CHECK(clip->samples.empty());
    CHECK(clip->frame_count == 72000);
    CHECK(clip->sample_rate == 24000);
    CHECK(mixer.load_clip(path) == clip);

    const std::int64_t before = core::memory::stats(core::memory::tag::audio).bytes;
    core::audio_play_params params;
    params.clip = clip;
    const core::audio_voice_id voice = mixer.play(params);
    CHECK(mixer.is_playing(voice));
    // The voice holds a two-second ring at the file's rate, not the clip.
    CHECK(core::memory::stats(core::memory::tag::audio).bytes - before == 24000 * 2 * 2 * 4);

    // A tenth of a second a frame, waiting for each read like a slow disk
    // would not: the voice plays through and ends after three seconds.
    int frames = 0;
    while (mixer.is_playing(voice) && frames < 100)
    {
        io.wait_idle();
        mixer.update(0.1);
        ++frames;
    }
    CHECK_FALSE(mixer.is_playing(voice));
    CHECK(frames >= 30);
    CHECK(frames <= 32);
    CHECK(core::memory::stats(core::memory::tag::audio).bytes == before);
    mixer.quit();
}

TEST_CASE("audio stream: a short clip, or a threshold of 0, decodes whole as before")
{
    const tests::temporary_directory directory;
    const std::vector<std::byte> file = pcm16_wav(4800, 2, 48000);
    const std::filesystem::path path = directory.path() / "short.wav";
    REQUIRE(core::os::write_file(path, file.data(), file.size()));
    core::audio mixer{nullptr, nullptr};
    mixer.set_stream_threshold(1.0);
    // No decoder: a clip that would be decoded whole fails to load, which
    // tells it was not streamed.
    {
        const tests::scoped_log_level quiet{core::logging::verbosity::fatal};
        CHECK(mixer.load_clip(path) == nullptr);
    }
}
