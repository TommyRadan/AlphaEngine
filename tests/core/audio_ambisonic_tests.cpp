// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <assets/audio_encode.hpp>
#include <core/audio/audio.hpp>
#include <core/audio/audio_backend.hpp>
#include <core/audio/audio_clip.hpp>
#include <core/audio/audio_speakers.hpp>
#include <core/audio/audio_types.hpp>
#include <core/audio/ogg_audio.hpp>
#include <core/audio/wav.hpp>
#include <core/math/constants.hpp>
#include <tests/support/test_support.hpp>

// First-order ambisonic clips (AmbiX: W, Y, Z, X, SN3D): a source encoded to one side decodes to that side's
// speakers, or ear, turned with the listener; and the four channels survive the Ogg decoder and a stream.
namespace
{
    struct fake_output : core::audio_output
    {
        explicit fake_output(std::uint32_t native) : m_native{native} {}

        bool open(std::uint32_t, std::uint32_t channels, render_function render, std::string&) override
        {
            *m_render = std::move(render);
            *m_opened = channels;
            return true;
        }

        void close() override
        {
            *m_render = nullptr;
        }

        std::string name() const override
        {
            return "fake";
        }

        std::uint32_t device_channels() override
        {
            return m_native;
        }

        std::uint32_t m_native;
        std::shared_ptr<render_function> m_render = std::make_shared<render_function>();
        std::shared_ptr<std::uint32_t> m_opened = std::make_shared<std::uint32_t>(0);
    };

    // A mixer of @p speakers over a device of @p native channels, with a listener at the origin facing @p forward
    // (with +Z up).
    struct fixture
    {
        fixture(core::audio_speakers speakers, std::uint32_t native, core::math::vec3 forward = {1.0f, 0.0f, 0.0f})
        {
            auto output = std::make_unique<fake_output>(native);
            render = output->m_render;
            opened = output->m_opened;
            mixer = std::make_unique<core::audio>(std::move(output), nullptr);
            mixer->set_speakers(speakers);
            mixer->init();
            const core::audio::listener_token listener = mixer->attach_listener();
            // The right axis: forward x up.
            const core::math::vec3 right{forward.y, -forward.x, 0.0f};
            mixer->set_listener_transform(listener, {0.0f, 0.0f, 0.0f}, right);
        }

        ~fixture()
        {
            mixer->quit();
        }

        fixture(const fixture&) = delete;
        fixture& operator=(const fixture&) = delete;
        fixture(fixture&&) = delete;
        fixture& operator=(fixture&&) = delete;

        // Each output channel's energy over @p frames frames after the first block.
        std::vector<float> energy(std::size_t frames = 4096) const
        {
            const std::uint32_t channels = *opened;
            std::vector<float> skip(core::audio::k_block_frames * channels);
            (*render)(skip.data(), core::audio::k_block_frames);
            std::vector<float> block(frames * channels, 0.0f);
            (*render)(block.data(), frames);
            std::vector<float> sums(channels, 0.0f);
            for (std::size_t frame = 0; frame < frames; ++frame)
            {
                for (std::size_t channel = 0; channel < channels; ++channel)
                {
                    sums[channel] += block[frame * channels + channel] * block[frame * channels + channel];
                }
            }
            return sums;
        }

        std::shared_ptr<core::audio_output::render_function> render;
        std::shared_ptr<std::uint32_t> opened;
        std::unique_ptr<core::audio> mixer;
    };

    // A second of a 500 Hz tone encoded at @p azimuth degrees to the left of +X, as AmbiX frames (W, Y, Z, X).
    std::vector<float> encoded_tone(float azimuth)
    {
        const float radians = azimuth * core::math::pi / 180.0f;
        std::vector<float> samples(48000 * 4);
        for (std::size_t frame = 0; frame < 48000; ++frame)
        {
            const float s = 0.5f * std::sin(core::math::two_pi * 500.0f * static_cast<float>(frame) / 48000.0f);
            samples[frame * 4 + 0] = s;
            samples[frame * 4 + 1] = s * std::sin(radians);
            samples[frame * 4 + 2] = 0.0f;
            samples[frame * 4 + 3] = s * std::cos(radians);
        }
        return samples;
    }

    std::shared_ptr<core::audio_clip> field_clip(float azimuth)
    {
        auto clip = std::make_shared<core::audio_clip>();
        clip->samples = encoded_tone(azimuth);
        clip->channels = 4;
        clip->ambisonic = true;
        clip->frame_count = 48000;
        return clip;
    }

    core::audio_play_params looping(std::shared_ptr<core::audio_clip> clip)
    {
        core::audio_play_params params;
        params.clip = std::move(clip);
        params.loop = true;
        return params;
    }

    // A 16-bit PCM WAV file of @p channels channels holding @p samples (interleaved) at 48 kHz.
    std::vector<std::byte> wav_file(const std::vector<float>& samples, std::uint16_t channels)
    {
        std::vector<std::byte> bytes;
        const auto put = [&bytes](const void* data, std::size_t size)
        {
            const auto* at = static_cast<const std::byte*>(data);
            bytes.insert(bytes.end(), at, at + size);
        };
        const auto u32 = [&put](std::uint32_t value) { put(&value, 4); };
        const auto u16 = [&put](std::uint16_t value) { put(&value, 2); };
        const auto data_bytes = static_cast<std::uint32_t>(samples.size() * 2);
        put("RIFF", 4);
        u32(36 + data_bytes);
        put("WAVEfmt ", 8);
        u32(16);
        u16(1);
        u16(channels);
        u32(48000);
        u32(48000u * channels * 2u);
        u16(static_cast<std::uint16_t>(channels * 2));
        u16(16);
        put("data", 4);
        u32(data_bytes);
        for (const float sample : samples)
        {
            u16(static_cast<std::uint16_t>(static_cast<std::int16_t>(std::lround(sample * 32767.0f))));
        }
        return bytes;
    }
} // namespace

TEST_CASE("audio ambisonics: a source encoded at 90 degrees decodes mostly to the left, on any speakers")
{
    // The web build plays stereo alone (core::audio::set_speakers).
#if !defined(__EMSCRIPTEN__)
    // 5.1: the left speakers (front left, back left) against the right ones; the LFE silent without a send.
    {
        fixture audio{core::audio_speakers::surround_51, 6};
        audio.mixer->play(looping(field_clip(90.0f)));
        audio.mixer->update(0.0);
        const std::vector<float> energy = audio.energy();
        CHECK(energy[0] + energy[4] > 4.0f * (energy[1] + energy[5]));
        CHECK(energy[3] == 0.0f);
    }
    // 7.1: the side-left speaker the loudest.
    {
        fixture audio{core::audio_speakers::surround_71, 8};
        audio.mixer->play(looping(field_clip(90.0f)));
        audio.mixer->update(0.0);
        const std::vector<float> energy = audio.energy();
        CHECK(std::max_element(energy.begin(), energy.end()) - energy.begin() == 6);
        CHECK(energy[6] > 4.0f * energy[7]);
    }
#endif
    // Stereo: two cardioids to the sides.
    {
        fixture audio{core::audio_speakers::stereo, 2};
        audio.mixer->play(looping(field_clip(90.0f)));
        audio.mixer->update(0.0);
        const std::vector<float> energy = audio.energy();
        CHECK(energy[0] > 4.0f * energy[1]);
    }
    // Headphones: virtual speakers placed through the head model, the left ear the louder (by less than a speaker
    // to the side: the head shades a 500 Hz tone little, and a first-order field is broad).
    {
        fixture audio{core::audio_speakers::headphones, 2};
        audio.mixer->play(looping(field_clip(90.0f)));
        audio.mixer->update(0.0);
        const std::vector<float> energy = audio.energy();
        CHECK(energy[0] > 1.2f * energy[1]);
    }
}

TEST_CASE("audio ambisonics: the field turns with the listener")
{
    // Facing +Y, the field's left (+Y) is straight ahead: both sides alike.
    fixture ahead{core::audio_speakers::stereo, 2, {0.0f, 1.0f, 0.0f}};
    ahead.mixer->play(looping(field_clip(90.0f)));
    ahead.mixer->update(0.0);
    std::vector<float> energy = ahead.energy();
    CHECK(energy[0] == doctest::Approx(energy[1]).epsilon(0.01));
    // Facing -X, the field's front (+X) is behind and its left (+Y) to the right.
    fixture behind{core::audio_speakers::stereo, 2, {-1.0f, 0.0f, 0.0f}};
    behind.mixer->play(looping(field_clip(90.0f)));
    behind.mixer->update(0.0);
    energy = behind.energy();
    CHECK(energy[1] > 4.0f * energy[0]);
}

TEST_CASE("audio ambisonics: four channels survive the Ogg decoder, which a stereo output refuses")
{
    assets::pcm_audio pcm;
    pcm.channels = 4;
    pcm.sample_rate = 48000;
    pcm.samples = encoded_tone(90.0f);
    std::string error;
    const std::vector<std::byte> ogg = assets::encode_ogg_vorbis(pcm, 0.6f, error);
    REQUIRE_MESSAGE(!ogg.empty(), error);
    const std::optional<core::ogg_audio_info> info =
        core::read_ogg_audio_info(ogg.data(), ogg.size(), ogg.data(), ogg.size());
    REQUIRE(info.has_value());
    CHECK(info->channels == 4);

    core::ogg_audio_decoder decoder{4};
    decoder.feed(ogg.data(), ogg.size());
    std::vector<float> decoded(48000 * 4);
    const std::size_t frames = decoder.decode(decoded.data(), 48000);
    CHECK_FALSE(decoder.failed());
    CHECK(frames == 48000);
    // W and Y alike (the source is to the left), X near silent.
    float w = 0.0f;
    float y = 0.0f;
    float x = 0.0f;
    for (std::size_t frame = 1000; frame < frames; ++frame)
    {
        w += decoded[frame * 4] * decoded[frame * 4];
        y += decoded[frame * 4 + 1] * decoded[frame * 4 + 1];
        x += decoded[frame * 4 + 3] * decoded[frame * 4 + 3];
    }
    CHECK(y == doctest::Approx(w).epsilon(0.1));
    CHECK(x < 0.05f * w);

    core::ogg_audio_decoder stereo;
    stereo.feed(ogg.data(), ogg.size());
    std::vector<float> out(1024 * 2);
    stereo.decode(out.data(), 1024);
    CHECK(stereo.failed());
}

TEST_CASE("audio ambisonics: a clip its settings call ambisonic streams with its four channels and plays as a field")
{
    tests::temporary_directory directory;
    const std::vector<std::byte> bytes = wav_file(encoded_tone(90.0f), 4);
    const std::filesystem::path path =
        directory.write_file("field.wav", std::string(reinterpret_cast<const char*>(bytes.data()), bytes.size()));
    const std::optional<core::wav_layout> layout = core::read_wav_layout(bytes.data(), bytes.size());
    REQUIRE(layout.has_value());
    CHECK(core::wav_streamable(*layout, 4));
    CHECK_FALSE(core::wav_streamable(*layout));

    fixture audio{core::audio_speakers::stereo, 2};
    audio.mixer->set_stream_threshold(0.5);
    audio.mixer->set_clip_settings_resolver([](const std::filesystem::path&)
                                            { return core::audio_clip_settings{true}; });
    const std::shared_ptr<core::audio_clip> clip = audio.mixer->load_clip(path);
    REQUIRE(clip != nullptr);
    CHECK(clip->ambisonic);
    CHECK(clip->channels == 4);
    REQUIRE(clip->stream.has_value());
    audio.mixer->play(looping(clip));
    audio.mixer->update(0.0);
    const std::vector<float> energy = audio.energy();
    CHECK(energy[0] > 4.0f * energy[1]);
}
