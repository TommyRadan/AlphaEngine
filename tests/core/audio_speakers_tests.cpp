// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <core/audio/audio.hpp>
#include <core/audio/audio_backend.hpp>
#include <core/audio/audio_clip.hpp>
#include <core/audio/audio_effects.hpp>
#include <core/audio/audio_settings.hpp>
#include <core/audio/audio_speakers.hpp>
#include <core/audio/audio_types.hpp>
#include <core/math/constants.hpp>

// Speaker layouts: where vector-base amplitude panning places a source, the standard downmix, and the mix through
// fake devices of six and eight channels (and a stereo one a surround mix is folded into).
namespace
{
    constexpr float k_minus_3_db = 0.70710678f;

    // A device that plays @p native channels and records the channels it was opened with.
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
            *m_opened = 0;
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

    // Whether the mixer takes a layout of more than two channels. A browser plays two, so on the web a larger layout
    // falls back to stereo (core::audio::set_speakers).
#if defined(__EMSCRIPTEN__)
    constexpr bool plays_surround = false;
#else
    constexpr bool plays_surround = true;
#endif

    // A mixer of @p speakers over a device of @p native channels, with a listener at the origin facing +X (its
    // right -Y).
    struct fixture
    {
        fixture(core::audio_speakers speakers, std::uint32_t native)
        {
            auto output = std::make_unique<fake_output>(native);
            render = output->m_render;
            opened = output->m_opened;
            mixer = std::make_unique<core::audio>(std::move(output), nullptr);
            mixer->set_speakers(speakers);
            mixer->init();
            listener = mixer->attach_listener();
            mixer->set_listener_transform(listener, {0.0f, 0.0f, 0.0f}, {0.0f, -1.0f, 0.0f});
        }

        ~fixture()
        {
            mixer->quit();
        }

        fixture(const fixture&) = delete;
        fixture& operator=(const fixture&) = delete;
        fixture(fixture&&) = delete;
        fixture& operator=(fixture&&) = delete;

        // The last frame of @p frames frames pulled from the device, its channels.
        std::vector<float> frame(std::size_t frames = 8) const
        {
            const std::uint32_t channels = *opened;
            std::vector<float> block(frames * channels, 0.0f);
            (*render)(block.data(), frames);
            return {block.end() - static_cast<std::ptrdiff_t>(channels), block.end()};
        }

        std::shared_ptr<core::audio_output::render_function> render;
        std::shared_ptr<std::uint32_t> opened;
        std::unique_ptr<core::audio> mixer;
        core::audio::listener_token listener{0};
    };

    // A looping mono clip of a constant level.
    std::shared_ptr<core::audio_clip> constant_clip()
    {
        auto clip = std::make_shared<core::audio_clip>();
        clip->frame_count = 4096;
        clip->source_channels = 1;
        clip->samples.assign(static_cast<std::size_t>(clip->frame_count) * 2, 0.5f);
        return clip;
    }

    // A spatial voice of a constant clip 5 m away at @p azimuth degrees to the listener's left, at full gain there.
    core::audio_play_params at_azimuth(float azimuth)
    {
        const float radians = azimuth * core::math::pi / 180.0f;
        core::audio_play_params params;
        params.clip = constant_clip();
        params.loop = true;
        params.spatial = true;
        params.position = {5.0f * std::cos(radians), 5.0f * std::sin(radians), 0.0f};
        params.min_distance = 10.0f;
        params.max_distance = 100.0f;
        return params;
    }

    std::size_t loudest(const std::vector<float>& frame)
    {
        return static_cast<std::size_t>(std::max_element(frame.begin(), frame.end()) - frame.begin());
    }
} // namespace

TEST_CASE("audio speakers: the layouts' names, channels and LFE")
{
    CHECK(core::channel_count(core::audio_speakers::stereo) == 2);
    CHECK(core::channel_count(core::audio_speakers::headphones) == 2);
    CHECK(core::channel_count(core::audio_speakers::quad) == 4);
    CHECK(core::channel_count(core::audio_speakers::surround_51) == 6);
    CHECK(core::channel_count(core::audio_speakers::surround_71) == 8);
    CHECK(core::lfe_channel(core::audio_speakers::surround_51) == 3);
    CHECK(core::lfe_channel(core::audio_speakers::quad) == core::k_no_audio_channel);
    CHECK(core::audio_speakers_from_string("5.1") == core::audio_speakers::surround_51);
    CHECK(core::to_string(core::audio_speakers::surround_71) == "7.1");
    CHECK_FALSE(core::audio_speakers_from_string("9.1").has_value());
}

TEST_CASE("audio speakers: vector-base amplitude panning places a source between its two speakers at constant power")
{
    const auto power = [](const std::array<float, core::k_max_audio_channels>& gains)
    {
        float sum = 0.0f;
        for (const float gain : gains)
        {
            sum += gain * gain;
        }
        return sum;
    };
    // On a speaker, from it alone.
    std::array<float, core::k_max_audio_channels> gains = core::vbap_gains(core::audio_speakers::surround_51, 30.0f);
    CHECK(gains[0] == doctest::Approx(1.0f));
    CHECK(gains[2] == doctest::Approx(0.0f).epsilon(1e-6));
    // Halfway between the centre and the front left, the two alike.
    gains = core::vbap_gains(core::audio_speakers::surround_51, 15.0f);
    CHECK(gains[0] == doctest::Approx(gains[2]));
    CHECK(power(gains) == doctest::Approx(1.0f));
    // Straight behind, the back pair alike; the LFE never.
    gains = core::vbap_gains(core::audio_speakers::surround_51, 180.0f);
    CHECK(gains[4] == doctest::Approx(gains[5]));
    CHECK(gains[4] > 0.5f);
    CHECK(gains[3] == 0.0f);
    CHECK(power(gains) == doctest::Approx(1.0f));
    // 7.1's side speakers take a source to the side.
    gains = core::vbap_gains(core::audio_speakers::surround_71, 90.0f);
    CHECK(gains[6] == doctest::Approx(1.0f));
    gains = core::vbap_gains(core::audio_speakers::surround_71, -120.0f);
    CHECK(gains[7] > 0.0f);
    CHECK(gains[5] > 0.0f);
    CHECK(power(gains) == doctest::Approx(1.0f));
    // A stereo pair takes a source behind it on both, at constant power.
    gains = core::vbap_gains(core::audio_speakers::stereo, 180.0f);
    CHECK(gains[0] == doctest::Approx(gains[1]));
    CHECK(power(gains) == doctest::Approx(1.0f));
}

TEST_CASE("audio speakers: the 5.1 to stereo downmix uses the standard coefficients")
{
    const auto matrix = core::downmix_matrix(core::audio_speakers::surround_51, 2);
    // L = FL + 0.7071 C + 0.7071 Ls; R = FR + 0.7071 C + 0.7071 Rs; the LFE dropped.
    const std::array<float, 6> left{1.0f, 0.0f, k_minus_3_db, 0.0f, k_minus_3_db, 0.0f};
    const std::array<float, 6> right{0.0f, 1.0f, k_minus_3_db, 0.0f, 0.0f, k_minus_3_db};
    for (std::size_t channel = 0; channel < 6; ++channel)
    {
        CHECK(matrix[0][channel] == doctest::Approx(left[channel]));
        CHECK(matrix[1][channel] == doctest::Approx(right[channel]));
    }

    // 7.1 to 5.1 keeps the five and folds each side into its back; 5.1 to quad keeps the backs and splits the centre.
    const auto seven = core::downmix_matrix(core::audio_speakers::surround_71, 6);
    CHECK(seven[4][4] == 1.0f);
    CHECK(seven[4][6] == 1.0f);
    CHECK(seven[5][7] == 1.0f);
    CHECK(seven[3][3] == 1.0f);
    const auto quad = core::downmix_matrix(core::audio_speakers::surround_51, 4);
    CHECK(quad[0][2] == doctest::Approx(k_minus_3_db));
    CHECK(quad[2][4] == 1.0f);
    CHECK(quad[0][3] == 0.0f);
    // Mono is the stereo fold's two at -3 dB.
    const auto mono = core::downmix_matrix(core::audio_speakers::stereo, 1);
    CHECK(mono[0][0] == doctest::Approx(k_minus_3_db));
    CHECK(mono[0][1] == doctest::Approx(k_minus_3_db));

    CHECK(core::output_channels(core::audio_speakers::surround_51, 0) == 6);
    CHECK(core::output_channels(core::audio_speakers::surround_51, 8) == 6);
    CHECK(core::output_channels(core::audio_speakers::surround_71, 6) == 6);
    CHECK(core::output_channels(core::audio_speakers::surround_71, 5) == 4);
    CHECK(core::output_channels(core::audio_speakers::surround_51, 2) == 2);
    CHECK(core::output_channels(core::audio_speakers::stereo, 1) == 1);
}

TEST_CASE("audio speakers: through a six-channel device, a source to the front left lands in the front-left speaker" *
          doctest::skip(!plays_surround))
{
    fixture audio{core::audio_speakers::surround_51, 6};
    REQUIRE(*audio.opened == 6);
    CHECK(audio.mixer->channels() == 6);
    CHECK(audio.mixer->output_channels() == 6);

    audio.mixer->play(at_azimuth(30.0f));
    audio.mixer->update(0.0);
    std::vector<float> frame = audio.frame();
    CHECK(loudest(frame) == 0);
    CHECK(frame[0] == doctest::Approx(0.5f));
    for (std::size_t channel = 1; channel < 6; ++channel)
    {
        CHECK(std::abs(frame[channel]) < 1e-5f);
    }
}

TEST_CASE("audio speakers: behind and to the right, the voice lands in the back right; the LFE takes its send" *
          doctest::skip(!plays_surround))
{
    fixture audio{core::audio_speakers::surround_51, 6};
    core::audio_play_params params = at_azimuth(-110.0f);
    params.lfe_send = 0.5f;
    const core::audio_voice_id voice = audio.mixer->play(params);
    audio.mixer->update(0.0);
    std::vector<float> frame = audio.frame();
    CHECK(loudest(frame) == 5);
    CHECK(frame[5] == doctest::Approx(0.5f));
    CHECK(frame[3] == doctest::Approx(0.25f));
    CHECK(std::abs(frame[0]) < 1e-5f);

    audio.mixer->set_lfe_send(voice, 0.0f);
    frame = audio.frame();
    CHECK(frame[3] == 0.0f);

    // A non-spatial voice plays on the front pair.
    audio.mixer->stop(voice);
    core::audio_play_params flat;
    flat.clip = constant_clip();
    flat.loop = true;
    audio.mixer->play(flat);
    audio.mixer->update(0.0);
    frame = audio.frame(core::audio::k_block_frames * 2);
    CHECK(frame[0] == doctest::Approx(0.5f));
    CHECK(frame[1] == doctest::Approx(0.5f));
    for (std::size_t channel = 2; channel < 6; ++channel)
    {
        CHECK(frame[channel] == 0.0f);
    }
}

TEST_CASE("audio speakers: through an eight-channel device, a source to the left lands in the side-left speaker" *
          doctest::skip(!plays_surround))
{
    fixture audio{core::audio_speakers::surround_71, 8};
    REQUIRE(*audio.opened == 8);
    audio.mixer->play(at_azimuth(90.0f));
    audio.mixer->update(0.0);
    const std::vector<float> frame = audio.frame();
    CHECK(loudest(frame) == 6);
    CHECK(frame[6] == doctest::Approx(0.5f));

    // A spread source the listener stands at the middle of is all around, alike on every speaker but the LFE.
    core::audio_play_params wide = at_azimuth(90.0f);
    wide.position = {0.0f, 0.0f, 0.0f};
    fixture all_around{core::audio_speakers::surround_71, 8};
    all_around.mixer->play(wide);
    all_around.mixer->update(0.0);
    const std::vector<float> spread = all_around.frame();
    for (std::size_t channel = 0; channel < 8; ++channel)
    {
        CHECK(spread[channel] == doctest::Approx(channel == 3 ? 0.0f : 0.5f / std::sqrt(7.0f)));
    }
}

TEST_CASE("audio speakers: a 5.1 mix on a stereo device is folded into it by the downmix" *
          doctest::skip(!plays_surround))
{
    fixture audio{core::audio_speakers::surround_51, 2};
    REQUIRE(*audio.opened == 2);
    CHECK(audio.mixer->channels() == 6);
    CHECK(audio.mixer->output_channels() == 2);
    // Straight ahead, from the centre speaker alone: -3 dB on each side.
    audio.mixer->play(at_azimuth(0.0f));
    audio.mixer->update(0.0);
    std::vector<float> frame = audio.frame();
    CHECK(frame[0] == doctest::Approx(0.5f * k_minus_3_db));
    CHECK(frame[1] == doctest::Approx(0.5f * k_minus_3_db));

    // Changing the layout while the device is open opens it again, with the new layout's channels.
    audio.mixer->set_speakers(core::audio_speakers::stereo);
    CHECK(*audio.opened == 2);
    CHECK(audio.mixer->channels() == 2);
    fixture wider{core::audio_speakers::stereo, 8};
    REQUIRE(*wider.opened == 2);
    wider.mixer->set_speakers(core::audio_speakers::quad);
    CHECK(*wider.opened == 4);
    CHECK(wider.mixer->output_channels() == 4);
}

TEST_CASE("audio speakers: a bus's effects run on every channel, made anew when the layout changes")
{
    fixture audio{core::audio_speakers::stereo, 8};
    core::audio_effect_params reverb;
    reverb.type = core::audio_effect_type::reverb;
    reverb.mix = 1.0f;
    const core::audio_effect_id effect = audio.mixer->add_effect(core::audio_buses::master, reverb);
    REQUIRE(effect != 0);
    audio.mixer->set_speakers(core::audio_speakers::surround_51);
    REQUIRE(*audio.opened == (plays_surround ? 6 : 2));
    REQUIRE(audio.mixer->effect_params(effect) != nullptr);

    // An impulse through the reverb: each channel but the LFE gets a tail of its own.
    core::audio_effect room{reverb, 48000, 6, 3};
    std::vector<float> samples(6 * 8000, 0.0f);
    for (std::size_t channel = 0; channel < 6; ++channel)
    {
        samples[channel] = 1.0f;
    }
    room.process(samples.data(), 8000);
    std::array<float, 6> energy{};
    for (std::size_t frame = 1; frame < 8000; ++frame)
    {
        for (std::size_t channel = 0; channel < 6; ++channel)
        {
            energy[channel] += samples[frame * 6 + channel] * samples[frame * 6 + channel];
        }
    }
    CHECK(energy[3] == 0.0f);
    CHECK(samples[3] == 1.0f);
    for (const std::size_t channel : {0, 1, 2, 4, 5})
    {
        CHECK(energy[channel] > 0.0f);
    }
    bool apart = false;
    for (std::size_t frame = 1; frame < 8000 && !apart; ++frame)
    {
        apart = samples[frame * 6 + 0] != samples[frame * 6 + 4];
    }
    CHECK(apart);

    // A delay and a compressor on six channels.
    core::audio_effect_params echo;
    echo.type = core::audio_effect_type::delay;
    echo.time = 0.01f;
    echo.mix = 0.5f;
    core::audio_effect delay{echo, 48000, 6};
    std::vector<float> pulse(6 * 1000, 0.0f);
    pulse[5] = 1.0f;
    delay.process(pulse.data(), 1000);
    CHECK(pulse[5] == doctest::Approx(0.5f));
    CHECK(pulse[480 * 6 + 5] == doctest::Approx(0.5f).epsilon(0.05));
    CHECK(pulse[480 * 6 + 0] == 0.0f);
}

TEST_CASE("audio speakers: headphones place a spatial voice through the head model")
{
    fixture audio{core::audio_speakers::headphones, 2};
    CHECK(audio.mixer->spatialization() == core::audio_spatialization::panning);
    audio.mixer->play(at_azimuth(60.0f));
    audio.mixer->update(0.0);
    audio.frame(core::audio::k_block_frames);
    CHECK(audio.mixer->binaural_voice_count() == 1);

    // Stereo speakers pan it, as the spatialization says.
    fixture stereo{core::audio_speakers::stereo, 2};
    stereo.mixer->play(at_azimuth(60.0f));
    stereo.mixer->update(0.0);
    stereo.frame(core::audio::k_block_frames);
    CHECK(stereo.mixer->binaural_voice_count() == 0);
}

TEST_CASE("audio settings: the speakers are a setting the mixer takes and gives back")
{
    const core::audio_speakers taken =
        plays_surround ? core::audio_speakers::surround_71 : core::audio_speakers::stereo;
    fixture audio{core::audio_speakers::stereo, 0};
    core::audio_settings settings;
    settings.speakers = core::audio_speakers::surround_71;
    core::apply_settings(*audio.mixer, settings);
    CHECK(audio.mixer->speakers() == taken);
    CHECK(*audio.opened == core::channel_count(taken));
    CHECK(core::capture_settings(*audio.mixer).speakers == taken);
    CHECK(core::to_json(settings)["speakers"] == "7.1");
}
