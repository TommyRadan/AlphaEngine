// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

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
#include <core/audio/audio_settings.hpp>
#include <core/audio/audio_spatial.hpp>
#include <core/audio/audio_types.hpp>
#include <core/math/constants.hpp>
#include <core/settings_registry.hpp>

// The Doppler shift, directivity, spread and air absorption of a spatial voice: the functions the mix evaluates,
// and the mix itself through a stand-in playback device the test pulls blocks from.
namespace
{
    constexpr std::size_t k_channels = core::audio::k_mixer_channels;
    constexpr float k_speed = core::k_default_speed_of_sound;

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

    // A mixer over a fake device with a listener at the origin, its right axis +X.
    struct fixture
    {
        fixture()
        {
            auto output = std::make_unique<fake_output>();
            render = output->m_render;
            mixer = std::make_unique<core::audio>(std::move(output), nullptr);
            mixer->init();
            listener = mixer->attach_listener();
            mixer->set_listener_transform(listener, {0.0f, 0.0f, 0.0f}, {1.0f, 0.0f, 0.0f});
        }

        ~fixture()
        {
            mixer->quit();
        }

        fixture(const fixture&) = delete;
        fixture& operator=(const fixture&) = delete;
        fixture(fixture&&) = delete;
        fixture& operator=(fixture&&) = delete;

        std::vector<float> pull(std::size_t frames) const
        {
            std::vector<float> block(frames * k_channels, 0.0f);
            (*render)(block.data(), frames);
            return block;
        }

        std::shared_ptr<core::audio_output::render_function> render;
        std::unique_ptr<core::audio> mixer;
        core::audio::listener_token listener{0};
    };

    // A looping mono sine of @p hertz at the mixer's rate, a whole number of periods long.
    std::shared_ptr<core::audio_clip> sine_clip(float hertz)
    {
        auto clip = std::make_shared<core::audio_clip>();
        clip->frame_count = core::audio::k_mixer_sample_rate;
        clip->source_channels = 1;
        clip->samples.resize(static_cast<std::size_t>(clip->frame_count) * k_channels);
        for (std::size_t i = 0; i < clip->frame_count; ++i)
        {
            const float value = std::sin(core::math::two_pi * hertz * static_cast<float>(i) /
                                         static_cast<float>(core::audio::k_mixer_sample_rate));
            clip->samples[i * 2 + 0] = value;
            clip->samples[i * 2 + 1] = value;
        }
        return clip;
    }

    // A looping clip of a constant level on both channels.
    std::shared_ptr<core::audio_clip> constant_clip()
    {
        auto clip = std::make_shared<core::audio_clip>();
        clip->frame_count = 4096;
        clip->source_channels = 1;
        clip->samples.assign(static_cast<std::size_t>(clip->frame_count) * k_channels, 0.5f);
        return clip;
    }

    core::audio_play_params spatial_params(std::shared_ptr<core::audio_clip> clip, const core::math::vec3& position)
    {
        core::audio_play_params params;
        params.clip = std::move(clip);
        params.loop = true;
        params.spatial = true;
        params.position = position;
        params.min_distance = 1.0f;
        params.max_distance = 100.0f;
        return params;
    }

    // The upward zero crossings of the channels' sum over @p block, a measure of its frequency.
    int rising_crossings(const std::vector<float>& block)
    {
        int crossings = 0;
        float previous = block[0] + block[1];
        for (std::size_t i = 1; i < block.size() / k_channels; ++i)
        {
            const float value = block[i * 2] + block[i * 2 + 1];
            if (previous < 0.0f && value >= 0.0f)
            {
                ++crossings;
            }
            previous = value;
        }
        return crossings;
    }

    // The pitch a 1 kHz sine at (10, 0, 0) plays at, moving at @p velocity: the rising crossings over a second.
    int heard_crossings(const core::math::vec3& velocity, float* rate = nullptr)
    {
        fixture audio;
        core::audio_play_params params = spatial_params(sine_clip(1000.0f), {10.0f, 0.0f, 0.0f});
        params.velocity = velocity;
        const core::audio_voice_id voice = audio.mixer->play(params);
        audio.mixer->update(0.0);
        if (rate != nullptr)
        {
            *rate = audio.mixer->doppler_rate(voice);
        }
        audio.pull(core::audio::k_block_frames);
        return rising_crossings(audio.pull(core::audio::k_mixer_sample_rate));
    }
} // namespace

TEST_CASE("audio doppler: the rate is the speed of sound over the closing speed, by the classic formula")
{
    const core::audio_doppler doppler;
    // A source closing in at a tenth of the speed of sound plays 1 / 0.9 of its pitch; one parting, 1 / 1.1.
    CHECK(core::doppler_rate({10.0f, 0.0f, 0.0f}, {-k_speed * 0.1f, 0.0f, 0.0f}, {}, {}, 1.0f, doppler) ==
          doctest::Approx(1.0f / 0.9f));
    CHECK(core::doppler_rate({10.0f, 0.0f, 0.0f}, {k_speed * 0.1f, 0.0f, 0.0f}, {}, {}, 1.0f, doppler) ==
          doctest::Approx(1.0f / 1.1f));
    // A listener closing in at a tenth of the speed of sound hears 1.1 of the pitch.
    CHECK(core::doppler_rate({10.0f, 0.0f, 0.0f}, {}, {}, {k_speed * 0.1f, 0.0f, 0.0f}, 1.0f, doppler) ==
          doctest::Approx(1.1f));
    // Moving across the line between them shifts nothing.
    CHECK(core::doppler_rate({10.0f, 0.0f, 0.0f}, {0.0f, 50.0f, 0.0f}, {}, {}, 1.0f, doppler) == doctest::Approx(1.0f));
    // The source's factor and the mix's scale both scale the speeds; 0 turns the shift off.
    CHECK(core::doppler_rate({10.0f, 0.0f, 0.0f}, {-k_speed * 0.05f, 0.0f, 0.0f}, {}, {}, 2.0f, doppler) ==
          doctest::Approx(1.0f / 0.9f));
    CHECK(core::doppler_rate({10.0f, 0.0f, 0.0f}, {-k_speed * 0.5f, 0.0f, 0.0f}, {}, {}, 0.0f, doppler) == 1.0f);
    CHECK(core::doppler_rate({10.0f, 0.0f, 0.0f}, {-k_speed * 0.5f, 0.0f, 0.0f}, {}, {}, 1.0f, {k_speed, 0.0f}) ==
          1.0f);
    // A source as fast as sound stays finite, within the clamp.
    const float fast = core::doppler_rate({10.0f, 0.0f, 0.0f}, {-k_speed * 4.0f, 0.0f, 0.0f}, {}, {}, 1.0f, doppler);
    CHECK(fast <= core::k_max_doppler_rate);
    CHECK(fast > 1.0f);
    // At the listener there is no line to move along.
    CHECK(core::doppler_rate({}, {-k_speed * 0.5f, 0.0f, 0.0f}, {}, {}, 1.0f, doppler) == 1.0f);
}

TEST_CASE("audio doppler: an approaching sine plays above its pitch and a receding one below, by the ratio")
{
    float still_rate = 0.0f;
    const int still = heard_crossings({0.0f, 0.0f, 0.0f}, &still_rate);
    CHECK(still_rate == 1.0f);
    CHECK(still == doctest::Approx(1000.0).epsilon(0.005));

    float approaching_rate = 0.0f;
    const int approaching = heard_crossings({-k_speed * 0.1f, 0.0f, 0.0f}, &approaching_rate);
    CHECK(approaching_rate == doctest::Approx(1.0f / 0.9f));
    CHECK(static_cast<double>(approaching) / static_cast<double>(still) == doctest::Approx(1.0 / 0.9).epsilon(0.005));

    float receding_rate = 0.0f;
    const int receding = heard_crossings({k_speed * 0.1f, 0.0f, 0.0f}, &receding_rate);
    CHECK(receding_rate == doctest::Approx(1.0f / 1.1f));
    CHECK(static_cast<double>(receding) / static_cast<double>(still) == doctest::Approx(1.0 / 1.1).epsilon(0.005));
}

TEST_CASE("audio doppler: the listener's velocity and the mix's settings shift a playing voice")
{
    fixture audio;
    const core::audio_voice_id voice = audio.mixer->play(spatial_params(sine_clip(1000.0f), {10.0f, 0.0f, 0.0f}));
    audio.mixer->update(0.0);
    CHECK(audio.mixer->doppler_rate(voice) == 1.0f);

    audio.mixer->set_listener_velocity(audio.listener, {k_speed * 0.1f, 0.0f, 0.0f});
    audio.mixer->update(0.0);
    CHECK(audio.mixer->doppler_rate(voice) == doctest::Approx(1.1f));
    audio.pull(core::audio::k_block_frames);
    CHECK(rising_crossings(audio.pull(core::audio::k_mixer_sample_rate)) == doctest::Approx(1100.0).epsilon(0.005));

    // The voice's own velocity adds to it; a scale of 0 turns the shift off.
    audio.mixer->set_velocity(voice, {-k_speed * 0.1f, 0.0f, 0.0f});
    CHECK(audio.mixer->doppler_rate(voice) == doctest::Approx(1.1f / 0.9f));
    audio.mixer->set_doppler({k_speed, 0.0f});
    CHECK(audio.mixer->doppler_rate(voice) == 1.0f);
    audio.mixer->update(0.0);
    audio.pull(core::audio::k_block_frames);
    CHECK(rising_crossings(audio.pull(core::audio::k_mixer_sample_rate)) == doctest::Approx(1000.0).epsilon(0.005));

    // A non-spatial voice and a stale handle have no shift.
    core::audio_play_params flat;
    flat.clip = sine_clip(1000.0f);
    CHECK(audio.mixer->doppler_rate(audio.mixer->play(flat)) == 1.0f);
    CHECK(audio.mixer->doppler_rate(core::audio_voice_id{}) == 1.0f);
}

TEST_CASE("audio directivity: a listener behind the cone hears the outer gain, and between the cones a blend")
{
    core::audio_cone cone;
    cone.inner_angle = 60.0f;
    cone.outer_angle = 180.0f;
    cone.outer_gain = 0.25f;
    const core::math::vec3 forward{1.0f, 0.0f, 0.0f};
    CHECK(core::cone_amount(cone, forward, {1.0f, 0.0f, 0.0f}) == 0.0f);
    CHECK(core::cone_amount(cone, forward, {-1.0f, 0.0f, 0.0f}) == 1.0f);
    // 60 degrees off the axis is halfway from the inner cone's edge (30) to the outer one's (90).
    const float halfway = core::cone_amount(cone, forward, {0.5f, std::sqrt(3.0f) * 0.5f, 0.0f});
    CHECK(halfway == doctest::Approx(0.5f));
    CHECK(core::cone_gain(cone, halfway) == doctest::Approx(0.625f));
    CHECK(core::cone_amount(core::audio_cone{}, forward, {-1.0f, 0.0f, 0.0f}) == 0.0f);

    // Through the mix: a speaker at the origin facing +X, heard from in front and from behind at the same distance.
    const auto level = [&cone](const core::math::vec3& listener_position)
    {
        fixture audio;
        audio.mixer->set_listener_transform(audio.listener, listener_position, {0.0f, 1.0f, 0.0f});
        core::audio_play_params params = spatial_params(constant_clip(), {0.0f, 0.0f, 0.0f});
        params.emitter.cone = cone;
        audio.mixer->play(params);
        audio.mixer->update(0.0);
        const std::vector<float> block = audio.pull(8);
        return block[0] + block[1];
    };
    const float in_front = level({5.0f, 0.0f, 0.0f});
    REQUIRE(in_front > 0.0f);
    CHECK(level({-5.0f, 0.0f, 0.0f}) / in_front == doctest::Approx(0.25f));
}

TEST_CASE("audio directivity: a voice turned away is muffled by the outer cone's low-pass")
{
    // A clip at the Nyquist frequency, which a low-pass all but removes.
    auto clip = std::make_shared<core::audio_clip>();
    clip->frame_count = 4096;
    clip->source_channels = 1;
    clip->samples.resize(static_cast<std::size_t>(clip->frame_count) * k_channels);
    for (std::size_t i = 0; i < clip->frame_count; ++i)
    {
        const float value = (i % 2 == 0) ? 0.5f : -0.5f;
        clip->samples[i * 2 + 0] = value;
        clip->samples[i * 2 + 1] = value;
    }
    const auto peak = [&clip](const core::math::vec3& forward)
    {
        fixture audio;
        audio.mixer->set_listener_transform(audio.listener, {5.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f});
        core::audio_play_params params = spatial_params(clip, {0.0f, 0.0f, 0.0f});
        params.forward = forward;
        params.emitter.cone.inner_angle = 90.0f;
        params.emitter.cone.outer_angle = 90.0f;
        params.emitter.cone.outer_cutoff = 300.0f;
        audio.mixer->play(params);
        audio.mixer->update(0.0);
        audio.pull(core::audio::k_mixer_sample_rate / 4);
        float most = 0.0f;
        for (const float sample : audio.pull(core::audio::k_block_frames))
        {
            most = std::max(most, std::abs(sample));
        }
        return most;
    };
    const float facing = peak({1.0f, 0.0f, 0.0f});
    REQUIRE(facing > 0.0f);
    CHECK(peak({-1.0f, 0.0f, 0.0f}) < facing * 0.1f);
}

TEST_CASE("audio spread: a listener inside a spread source hears it on both channels")
{
    // A source 2 m to the listener's right: a point is heard on the right alone.
    const auto channels = [](float spread, float distance)
    {
        fixture audio;
        core::audio_play_params params = spatial_params(constant_clip(), {distance, 0.0f, 0.0f});
        params.emitter.spread = spread;
        audio.mixer->play(params);
        audio.mixer->update(0.0);
        const std::vector<float> block = audio.pull(8);
        return std::pair{block[0], block[1]};
    };
    const auto [point_left, point_right] = channels(0.0f, 2.0f);
    CHECK(point_left == 0.0f);
    CHECK(point_right > 0.0f);

    // Halfway into a 4 m source it is half spread: both channels, the right still the louder.
    const auto [inside_left, inside_right] = channels(4.0f, 2.0f);
    CHECK(inside_left > 0.0f);
    CHECK(inside_right > inside_left);
    CHECK(inside_left / inside_right == doctest::Approx(0.5f));

    // Outside it, it is a point again; at its centre it is all around, alike on both.
    const auto [outside_left, outside_right] = channels(1.0f, 2.0f);
    CHECK(outside_left == 0.0f);
    CHECK(outside_right > 0.0f);
    CHECK(core::spread_amount(4.0f, 0.0f) == 1.0f);
    CHECK(core::spread_amount(4.0f, 3.0f) == doctest::Approx(0.25f));
    CHECK(core::spread_amount(0.0f, 0.0f) == 0.0f);
}

TEST_CASE("audio spread: through the head model, a voice at a spread source's centre reaches both ears alike")
{
    fixture audio;
    audio.mixer->set_spatialization(core::audio_spatialization::hrtf);
    audio.mixer->set_listener_transform(audio.listener, {0.0f, 0.0f, 0.0f}, {0.0f, -1.0f, 0.0f});
    core::audio_play_params params = spatial_params(constant_clip(), {0.0f, -0.5f, 0.0f});
    params.emitter.spread = 50.0f;
    audio.mixer->play(params);
    audio.mixer->update(0.0);
    audio.pull(core::audio::k_block_frames * 8);
    const std::vector<float> block = audio.pull(8);
    REQUIRE(block[0] > 0.0f);
    REQUIRE(block[1] > 0.0f);
    // 0.99 of the voice is diffuse: the ears differ by no more than the hundredth through the head model.
    CHECK(std::abs(block[0] - block[1]) < 0.05f * std::max(block[0], block[1]));
}

TEST_CASE("audio air absorption: the cutoff falls in octaves along its curve, and only while it is on")
{
    core::audio_air_absorption air;
    air.curve.min_distance = 10.0f;
    air.curve.max_distance = 110.0f;
    air.cutoff = 2000.0f;
    CHECK(core::air_absorption_cutoff(air, 200.0f) == 20000.0f);
    air.enabled = true;
    CHECK(core::air_absorption_cutoff(air, 5.0f) == doctest::Approx(20000.0f));
    CHECK(core::air_absorption_cutoff(air, 110.0f) == doctest::Approx(2000.0f));
    CHECK(core::air_absorption_cutoff(air, 300.0f) == doctest::Approx(2000.0f));
    // Halfway along the linear curve, halfway in octaves: the geometric mean.
    CHECK(core::air_absorption_cutoff(air, 60.0f) == doctest::Approx(std::sqrt(20000.0f * 2000.0f)));

    // A sanitised emitter keeps its values within range.
    core::audio_emitter wild;
    wild.doppler = -1.0f;
    wild.spread = -2.0f;
    wild.cone.inner_angle = 500.0f;
    wild.cone.outer_gain = 3.0f;
    wild.air.cutoff = 1.0f;
    const core::audio_emitter tame = core::sanitize(wild);
    CHECK(tame.doppler == 0.0f);
    CHECK(tame.spread == 0.0f);
    CHECK(tame.cone.inner_angle == 360.0f);
    CHECK(tame.cone.outer_gain == 1.0f);
    CHECK(tame.air.cutoff == 10.0f);
}

TEST_CASE("audio settings: the speed of sound and the Doppler scale reach the mixer")
{
    core::settings_registry registry;
    core::audio_settings settings;
    core::register_settings(registry, settings);
    settings.speed_of_sound = 300.0f;
    settings.doppler_scale = 2.5f;

    fixture audio;
    core::apply_settings(*audio.mixer, settings);
    CHECK(audio.mixer->doppler().speed_of_sound == 300.0f);
    CHECK(audio.mixer->doppler().scale == 2.5f);
    const core::audio_settings captured = core::capture_settings(*audio.mixer);
    CHECK(captured.speed_of_sound == 300.0f);
    CHECK(captured.doppler_scale == 2.5f);
    CHECK(core::to_json(captured)["doppler_scale"] == 2.5f);
}
