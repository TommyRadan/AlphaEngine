// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <core/audio/audio.hpp>
#include <core/audio/audio_backend.hpp>
#include <core/audio/audio_clip.hpp>
#include <core/audio/audio_hrtf.hpp>
#include <core/audio/audio_settings.hpp>
#include <core/math/constants.hpp>
#include <core/math/math.hpp>
#include <core/settings_registry.hpp>

// The head model is checked on its own (the cues of a direction, and the renderer's response to them) and through
// the mixer, driven by a stand-in playback device whose blocks the test pulls itself.
namespace
{
    constexpr std::size_t k_channels = core::audio::k_mixer_channels;
    constexpr float k_rate = static_cast<float>(core::audio::k_mixer_sample_rate);

    struct fake_output : core::audio_output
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
            return "fake";
        }

        std::shared_ptr<render_function> m_render = std::make_shared<render_function>();
    };

    // A mixer over a fake device with a listener at the origin facing the engine's forward (+X), its right -Y and
    // its up +Z, and a way to pull blocks from it.
    struct fixture
    {
        fixture()
        {
            auto output = std::make_unique<fake_output>();
            render = output->m_render;
            mixer = std::make_unique<core::audio>(std::move(output), nullptr);
            mixer->init();
            listener = mixer->attach_listener();
            mixer->set_listener_transform(listener, {0.0f, 0.0f, 0.0f}, core::math::world_right, core::math::world_up);
        }

        ~fixture()
        {
            mixer->quit();
        }

        fixture(const fixture&) = delete;
        fixture& operator=(const fixture&) = delete;
        fixture(fixture&&) = delete;
        fixture& operator=(fixture&&) = delete;

        // Hands the frame's changes over and renders @p frames frames, as the device would ask for them.
        std::vector<float> pull(std::size_t frames) const
        {
            mixer->update(0.0);
            std::vector<float> block(frames * k_channels, 0.0f);
            (*render)(block.data(), frames);
            return block;
        }

        std::shared_ptr<core::audio_output::render_function> render;
        std::unique_ptr<core::audio> mixer;
        core::audio::listener_token listener{0};
    };

    // A clip of @p frames frames of a sine at @p frequency Hz and @p amplitude, the same on both channels: from a
    // mono source when @p mono.
    std::shared_ptr<core::audio_clip> sine_clip(std::uint32_t frames, float frequency, float amplitude, bool mono)
    {
        auto clip = std::make_shared<core::audio_clip>();
        clip->frame_count = frames;
        clip->source_channels = mono ? 1 : 2;
        clip->samples.resize(static_cast<std::size_t>(frames) * k_channels);
        for (std::size_t i = 0; i < frames; ++i)
        {
            const float value = amplitude * std::sin(core::math::two_pi * frequency * static_cast<float>(i) / k_rate);
            clip->samples[i * 2 + 0] = value;
            clip->samples[i * 2 + 1] = value;
        }
        return clip;
    }

    // A clip of white noise in [-0.5, 0.5], from a mono source when @p mono (else its channels differ).
    std::shared_ptr<core::audio_clip> noise_clip(std::uint32_t frames, bool mono)
    {
        auto clip = std::make_shared<core::audio_clip>();
        clip->frame_count = frames;
        clip->source_channels = mono ? 1 : 2;
        clip->samples.resize(static_cast<std::size_t>(frames) * k_channels);
        std::uint32_t state = 2463534242u;
        const auto next = [&state]
        {
            state ^= state << 13u;
            state ^= state >> 17u;
            state ^= state << 5u;
            return static_cast<float>(state >> 8u) / 16777216.0f - 0.5f;
        };
        for (std::size_t i = 0; i < frames; ++i)
        {
            const float left = next();
            clip->samples[i * 2 + 0] = left;
            clip->samples[i * 2 + 1] = mono ? left : next();
        }
        return clip;
    }

    core::audio_play_params spatial(std::shared_ptr<core::audio_clip> clip, const core::math::vec3& position)
    {
        core::audio_play_params params;
        params.clip = std::move(clip);
        params.loop = true;
        params.spatial = true;
        params.position = position;
        // Full gain out to 100 m: the tests move the voice without changing how loud it is.
        params.min_distance = 100.0f;
        params.max_distance = 200.0f;
        return params;
    }

    // The renderer's response, per ear, to an impulse from @p direction.
    std::array<std::vector<float>, 2> impulse_response(const core::hrtf_direction& direction)
    {
        constexpr std::size_t k_length = 256;
        core::hrtf_renderer renderer{k_rate};
        renderer.begin_block(core::compute_hrtf_cues(direction, k_rate), 1.0f, k_length);
        std::array<std::vector<float>, 2> response;
        for (std::size_t frame = 0; frame < k_length; ++frame)
        {
            std::array<float, 2> ears{};
            renderer.render(frame == 0 ? 1.0f : 0.0f, frame, ears.data());
            response[0].push_back(ears[0]);
            response[1].push_back(ears[1]);
        }
        return response;
    }

    // The level, in dB, of @p response at @p frequency Hz.
    double level_db(const std::vector<float>& response, double frequency)
    {
        std::complex<double> sum{};
        const double omega = 2.0 * 3.14159265358979323846 * frequency / static_cast<double>(k_rate);
        for (std::size_t n = 0; n < response.size(); ++n)
        {
            sum += static_cast<double>(response[n]) * std::polar(1.0, -omega * static_cast<double>(n));
        }
        return 20.0 * std::log10(std::max(std::abs(sum), 1e-9));
    }

    // How far apart, in dB, two responses are between 4 and 16 kHz, where the outer ear's echoes and shadow act:
    // the root mean square of their difference every 250 Hz.
    double pinna_band_distance(const std::vector<float>& a, const std::vector<float>& b)
    {
        constexpr int k_steps = 48;
        double sum = 0.0;
        for (int step = 0; step <= k_steps; ++step)
        {
            const double frequency = 4000.0 + 250.0 * step;
            const double difference = level_db(a, frequency) - level_db(b, frequency);
            sum += difference * difference;
        }
        return std::sqrt(sum / (k_steps + 1));
    }

    // The first frame of @p samples (every @p stride-th, from @p offset) whose size reaches @p threshold.
    std::size_t onset(const std::vector<float>& samples, std::size_t offset, std::size_t stride, float threshold)
    {
        for (std::size_t frame = 0; offset + frame * stride < samples.size(); ++frame)
        {
            if (std::abs(samples[offset + frame * stride]) >= threshold)
            {
                return frame;
            }
        }
        return samples.size();
    }

    double energy(const std::vector<float>& samples, std::size_t channel)
    {
        double sum = 0.0;
        for (std::size_t i = channel; i < samples.size(); i += k_channels)
        {
            sum += static_cast<double>(samples[i]) * static_cast<double>(samples[i]);
        }
        return sum;
    }

    // The largest change between two frames running on one channel of @p samples.
    float largest_step(const std::vector<float>& samples)
    {
        float largest = 0.0f;
        for (std::size_t i = k_channels; i < samples.size(); ++i)
        {
            largest = std::max(largest, std::abs(samples[i] - samples[i - k_channels]));
        }
        return largest;
    }

    bool same_bits(const std::vector<float>& a, const std::vector<float>& b)
    {
        return a.size() == b.size() && std::memcmp(a.data(), b.data(), a.size() * sizeof(float)) == 0;
    }
} // namespace

TEST_CASE("audio hrtf: the spatialization modes have names")
{
    CHECK(core::to_string(core::audio_spatialization::panning) == "panning");
    CHECK(core::to_string(core::audio_spatialization::hrtf) == "hrtf");
    CHECK(core::audio_spatialization_from_string("hrtf") == core::audio_spatialization::hrtf);
    CHECK(core::audio_spatialization_from_string("panning") == core::audio_spatialization::panning);
    CHECK_FALSE(core::audio_spatialization_from_string("binaural").has_value());
}

TEST_CASE("audio hrtf: a sound on the left reaches the left ear first, and brighter")
{
    const core::hrtf_cues left = core::compute_hrtf_cues({-1.0f, 0.0f, 0.0f}, k_rate);
    CHECK(left.delay[0] == doctest::Approx(0.0f));
    // Round the head: (a / c)(1 + pi / 2), about 0.66 ms.
    CHECK(left.delay[1] / k_rate == doctest::Approx(0.000656).epsilon(0.02));
    CHECK(left.shadow[0] == doctest::Approx(2.0f));
    CHECK(left.shadow[1] < 0.5f);

    // Straight ahead, both ears hear it alike.
    const core::hrtf_cues ahead = core::compute_hrtf_cues({0.0f, 0.0f, 1.0f}, k_rate);
    CHECK(ahead.delay[0] == doctest::Approx(ahead.delay[1]));
    CHECK(ahead.shadow[0] == doctest::Approx(ahead.shadow[1]));

    // A zero direction is taken as straight ahead.
    const core::hrtf_cues none = core::compute_hrtf_cues({0.0f, 0.0f, 0.0f}, k_rate);
    CHECK(none.delay[0] == ahead.delay[0]);
    CHECK(none.echo_delay[1] == ahead.echo_delay[1]);
}

TEST_CASE("audio hrtf: through the mixer, a voice on the left is heard earlier and louder in the left ear")
{
    fixture audio;
    audio.mixer->set_spatialization(core::audio_spatialization::hrtf);
    CHECK(audio.mixer->spatialization() == core::audio_spatialization::hrtf);
    // A single click a second, so its arrival at each ear shows.
    auto clip = std::make_shared<core::audio_clip>();
    clip->frame_count = 48000;
    clip->source_channels = 1;
    clip->samples.assign(static_cast<std::size_t>(clip->frame_count) * k_channels, 0.0f);
    clip->samples[0] = 1.0f;
    clip->samples[1] = 1.0f;
    // The listener's left is +Y.
    audio.mixer->play(spatial(clip, {0.0f, 5.0f, 0.0f}));
    const std::vector<float> click = audio.pull(512);
    const std::size_t left_onset = onset(click, 0, k_channels, 0.05f);
    const std::size_t right_onset = onset(click, 1, k_channels, 0.05f);
    CHECK(left_onset < right_onset);
    // About 0.66 ms apart, the time round the head.
    CHECK(right_onset - left_onset >= 28);
    CHECK(right_onset - left_onset <= 34);
    CHECK(energy(click, 0) > 4.0 * energy(click, 1));

    fixture noise;
    noise.mixer->set_spatialization(core::audio_spatialization::hrtf);
    noise.mixer->play(spatial(noise_clip(48000, true), {0.0f, 5.0f, 0.0f}));
    const std::vector<float> heard = noise.pull(4096);
    CHECK(energy(heard, 0) > 4.0 * energy(heard, 1));
    CHECK(noise.mixer->binaural_voice_count() == 1);
}

TEST_CASE("audio hrtf: in front, behind, above and below sound apart where the outer ear acts")
{
    const std::array<core::hrtf_direction, 4> directions{{
        {0.0f, 0.0f, 1.0f},  // in front
        {0.0f, 0.0f, -1.0f}, // behind
        {0.0f, 1.0f, 0.0f},  // above
        {0.0f, -1.0f, 0.0f}, // below
    }};
    std::array<std::array<std::vector<float>, 2>, 4> responses;
    for (std::size_t index = 0; index < directions.size(); ++index)
    {
        responses[index] = impulse_response(directions[index]);
    }
    for (std::size_t a = 0; a < directions.size(); ++a)
    {
        for (std::size_t b = a + 1; b < directions.size(); ++b)
        {
            CAPTURE(a);
            CAPTURE(b);
            for (std::size_t ear = 0; ear < 2; ++ear)
            {
                // Several decibels apart between 4 and 16 kHz...
                CHECK(pinna_band_distance(responses[a][ear], responses[b][ear]) > 3.0);
                // ...and alike at low frequencies, which the head and the outer ear leave as they are.
                CHECK(std::abs(level_db(responses[a][ear], 300.0) - level_db(responses[b][ear], 300.0)) < 0.5);
            }
        }
    }
    // A sound in the median plane reaches both ears alike.
    for (const auto& response : responses)
    {
        CHECK(response[0] == response[1]);
    }
}

TEST_CASE("audio hrtf: the cues move smoothly as a direction moves round the head")
{
    // Small steps of a direction round each of the three great circles through the axes move every cue a little.
    for (int circle = 0; circle < 3; ++circle)
    {
        core::hrtf_cues previous{};
        for (int step = 0; step <= 3600; ++step)
        {
            const float angle = core::math::two_pi * static_cast<float>(step) / 3600.0f;
            const float c = std::cos(angle);
            const float s = std::sin(angle);
            const core::hrtf_direction direction = circle == 0   ? core::hrtf_direction{s, 0.0f, c}
                                                   : circle == 1 ? core::hrtf_direction{0.0f, s, c}
                                                                 : core::hrtf_direction{s, c, 0.0f};
            const core::hrtf_cues cues = core::compute_hrtf_cues(direction, k_rate);
            if (step > 0)
            {
                CAPTURE(circle);
                CAPTURE(step);
                for (std::size_t ear = 0; ear < 2; ++ear)
                {
                    CHECK(std::abs(cues.delay[ear] - previous.delay[ear]) < 0.1f);
                    CHECK(std::abs(cues.shadow[ear] - previous.shadow[ear]) < 0.01f);
                }
                for (std::size_t echo = 0; echo < core::hrtf_cues::k_pinna_echoes; ++echo)
                {
                    CHECK(std::abs(cues.echo_delay[echo] - previous.echo_delay[echo]) < 0.1f);
                }
            }
            previous = cues;
        }
    }
}

TEST_CASE("audio hrtf: a voice sweeping round the head, or jumping across it, plays without a click")
{
    // A 220 Hz sine at half scale changes by at most about 0.0144 a frame; a click is a far larger step.
    constexpr float k_bound = 0.03f;
    fixture audio;
    audio.mixer->set_spatialization(core::audio_spatialization::hrtf);
    const core::audio_voice_id voice = audio.mixer->play(spatial(sine_clip(48000, 220.0f, 0.5f, true), {5.0f, 0, 0}));
    std::vector<float> heard;
    for (int block = 0; block < 400; ++block)
    {
        const float angle = static_cast<float>(block) * 0.05f;
        core::math::vec3 position{5.0f * std::cos(angle), 5.0f * std::sin(angle), 0.0f};
        if (block >= 200 && block < 300)
        {
            // Round the vertical circle through the ears.
            position = {0.0f, 5.0f * std::cos(angle), 5.0f * std::sin(angle)};
        }
        else if (block >= 300)
        {
            // From one side to the other at every block.
            position = {0.0f, block % 2 == 0 ? 5.0f : -5.0f, 0.0f};
        }
        audio.mixer->set_position(voice, position);
        const std::vector<float> block_frames = audio.pull(core::audio::k_block_frames);
        heard.insert(heard.end(), block_frames.begin(), block_frames.end());
    }
    CHECK(largest_step(heard) < k_bound);
    CHECK(energy(heard, 0) > 0.0);

    // The listener turning instead of the voice moving: also smooth.
    fixture turning;
    turning.mixer->set_spatialization(core::audio_spatialization::hrtf);
    turning.mixer->play(spatial(sine_clip(48000, 220.0f, 0.5f, true), {5.0f, 0.0f, 0.0f}));
    std::vector<float> turned;
    for (int block = 0; block < 200; ++block)
    {
        const float angle = static_cast<float>(block) * 0.2f;
        turning.mixer->set_listener_transform(
            turning.listener, {0.0f, 0.0f, 0.0f}, {std::sin(angle), -std::cos(angle), 0.0f}, {0.0f, 0.0f, 1.0f});
        const std::vector<float> block_frames = turning.pull(core::audio::k_block_frames);
        turned.insert(turned.end(), block_frames.begin(), block_frames.end());
    }
    CHECK(largest_step(turned) < k_bound);
}

TEST_CASE("audio hrtf: switching spatialization while a voice plays crossfades, without a click")
{
    constexpr float k_bound = 0.03f;
    fixture audio;
    audio.mixer->play(spatial(sine_clip(48000, 220.0f, 0.5f, true), {0.0f, 5.0f, 2.0f}));
    std::vector<float> heard;
    for (int block = 0; block < 60; ++block)
    {
        if (block % 20 == 10)
        {
            audio.mixer->set_spatialization(core::audio_spatialization::hrtf);
        }
        else if (block % 20 == 0)
        {
            audio.mixer->set_spatialization(core::audio_spatialization::panning);
        }
        const std::vector<float> block_frames = audio.pull(core::audio::k_block_frames);
        heard.insert(heard.end(), block_frames.begin(), block_frames.end());
    }
    CHECK(largest_step(heard) < k_bound);
}

TEST_CASE("audio hrtf: with panning, the mix is bit for bit what it is without the head model")
{
    // The same voices, moving, on a mixer left at panning and on one switched to the head model and back before
    // they play, and the stereo and non-spatial voices with the head model on: neither changes a bit.
    const auto run = [](bool switch_back, bool hrtf_on, bool mono)
    {
        fixture audio;
        if (switch_back)
        {
            audio.mixer->set_spatialization(core::audio_spatialization::hrtf);
            audio.pull(core::audio::k_block_frames);
            audio.mixer->set_spatialization(core::audio_spatialization::panning);
        }
        if (hrtf_on)
        {
            audio.mixer->set_spatialization(core::audio_spatialization::hrtf);
        }
        core::audio_play_params moving = spatial(noise_clip(3000, mono), {3.0f, 0.0f, 0.0f});
        moving.min_distance = 1.0f;
        moving.max_distance = 20.0f;
        const core::audio_voice_id voice = audio.mixer->play(moving);
        core::audio_play_params flat;
        flat.clip = noise_clip(777, true);
        flat.loop = true;
        flat.pan = -0.4f;
        flat.gain = 0.7f;
        audio.mixer->play(flat);
        std::vector<float> heard;
        for (int block = 0; block < 80; ++block)
        {
            const float angle = static_cast<float>(block) * 0.07f;
            audio.mixer->set_position(voice, {4.0f * std::cos(angle), 4.0f * std::sin(angle), std::sin(angle)});
            if (block == 30)
            {
                audio.mixer->set_occlusion(voice, 0.4f, 900.0f);
            }
            const std::vector<float> block_frames = audio.pull(300);
            heard.insert(heard.end(), block_frames.begin(), block_frames.end());
        }
        CHECK(audio.mixer->binaural_voice_count() == (hrtf_on && mono ? 1u : 0u));
        return heard;
    };

    const std::vector<float> mono = run(false, false, true);
    CHECK(same_bits(mono, run(true, false, true)));
    CHECK_FALSE(same_bits(mono, run(false, true, true)));

    const std::vector<float> stereo = run(false, false, false);
    CHECK(same_bits(stereo, run(true, false, false)));
    CHECK(same_bits(stereo, run(false, true, false)));
}

TEST_CASE("audio hrtf: the listener's up axis tells above from below")
{
    const auto heard = [](const core::math::vec3& position, const core::math::vec3& up)
    {
        fixture audio;
        audio.mixer->set_spatialization(core::audio_spatialization::hrtf);
        audio.mixer->set_listener_transform(audio.listener, {0.0f, 0.0f, 0.0f}, core::math::world_right, up);
        audio.mixer->play(spatial(noise_clip(4800, true), position));
        return audio.pull(2048);
    };
    const std::vector<float> above = heard({0.0f, 0.0f, 5.0f}, {0.0f, 0.0f, 1.0f});
    const std::vector<float> below = heard({0.0f, 0.0f, -5.0f}, {0.0f, 0.0f, 1.0f});
    CHECK_FALSE(same_bits(above, below));
    // Turned over, the listener hears the sound above as it heard the one below.
    CHECK(same_bits(below, heard({0.0f, 0.0f, 5.0f}, {0.0f, 0.0f, -1.0f})));
}

TEST_CASE("audio hrtf: the mixer counts the voices it places through the head model")
{
    fixture audio;
    audio.mixer->play(spatial(noise_clip(4800, true), {2.0f, 0.0f, 0.0f}));
    audio.mixer->play(spatial(noise_clip(4800, false), {2.0f, 0.0f, 0.0f}));
    audio.pull(core::audio::k_block_frames);
    CHECK(audio.mixer->binaural_voice_count() == 0);

    audio.mixer->set_spatialization(core::audio_spatialization::hrtf);
    audio.pull(core::audio::k_block_frames);
    // The mono voice, not the stereo one.
    CHECK(audio.mixer->binaural_voice_count() == 1);

    // No listener, nothing placed.
    audio.mixer->set_listener_enabled(audio.listener, false);
    audio.pull(core::audio::k_block_frames);
    CHECK(audio.mixer->binaural_voice_count() == 0);
}

TEST_CASE("audio hrtf: a decoded clip knows whether its source is mono")
{
    core::audio mixer{nullptr, nullptr};
    const std::filesystem::path fixtures =
        std::filesystem::path{ALPHAENGINE_SOURCE_DIR} / "tests" / "fixtures" / "audio";
    const std::shared_ptr<core::audio_clip> mono = mixer.load_clip(fixtures / "sine_441hz_mono_44k.ogg");
    REQUIRE(mono != nullptr);
    CHECK(mono->source_channels == 1);
    const std::shared_ptr<core::audio_clip> stereo = mixer.load_clip(fixtures / "sine_480hz_stereo.opus");
    REQUIRE(stereo != nullptr);
    CHECK(stereo->source_channels == 2);
}

TEST_CASE("audio settings: audio.spatialization turns the head model on, and is read back")
{
    core::audio_settings settings;
    CHECK(settings.spatialization == core::audio_spatialization::panning);
    core::settings_registry registry;
    core::register_settings(registry, settings);
    registry.apply_json(R"({"audio": {"spatialization": "hrtf"}})");
    CHECK(settings.spatialization == core::audio_spatialization::hrtf);
    // A name no mode has is skipped, keeping what was there.
    registry.apply_json(R"({"audio": {"spatialization": "surround"}})");
    CHECK(settings.spatialization == core::audio_spatialization::hrtf);
    CHECK(registry.help_lines_for("audio").find("--audio-spatialization") != std::string::npos);

    core::audio mixer{nullptr, nullptr};
    CHECK(mixer.spatialization() == core::audio_spatialization::panning);
    core::apply_settings(mixer, settings);
    CHECK(mixer.spatialization() == core::audio_spatialization::hrtf);
    const core::audio_settings captured = core::capture_settings(mixer);
    CHECK(captured.spatialization == core::audio_spatialization::hrtf);
    CHECK(core::to_json(captured)["spatialization"] == "hrtf");
}
