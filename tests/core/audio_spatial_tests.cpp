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
#include <core/audio/audio_spatial.hpp>
#include <core/math/constants.hpp>

// Doppler, directivity, spread and air absorption: the functions alone, then
// a mixer over a stand-in device the test pulls, as the device's thread would.
// The listener stands at the origin with its right along +X, so a source on
// the +Y axis is straight ahead (pan 0: both channels at the voice's gain)
// and one on the +X axis is hard right.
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
            mixer->update(0.0);
            std::vector<float> block(frames * k_channels, -2.0f);
            (*render)(block.data(), frames);
            return block;
        }

        std::shared_ptr<core::audio_output::render_function> render;
        std::unique_ptr<core::audio> mixer;
        core::audio::listener_token listener{0};
    };

    // A looping clip of @p frames frames: a sine of @p hertz, or the sign of a Nyquist tone (+-0.5) with @p hertz
    // of 0.
    std::shared_ptr<core::audio_clip> tone(float hertz, std::uint32_t frames = 48000)
    {
        auto clip = std::make_shared<core::audio_clip>();
        clip->frame_count = frames;
        clip->source_channels = 1;
        clip->samples.resize(static_cast<std::size_t>(frames) * k_channels);
        for (std::size_t i = 0; i < frames; ++i)
        {
            const float value = hertz > 0.0f
                                    ? 0.5f * std::sin(core::math::two_pi * hertz * static_cast<float>(i) / k_rate)
                                    : (i % 2 == 0 ? 0.5f : -0.5f);
            clip->samples[i * 2 + 0] = value;
            clip->samples[i * 2 + 1] = value;
        }
        return clip;
    }

    // A looping spatial voice of @p clip at @p position, at full gain to a hundred metres.
    core::audio_play_params spatial(std::shared_ptr<core::audio_clip> clip, const core::math::vec3& position)
    {
        core::audio_play_params params;
        params.clip = std::move(clip);
        params.loop = true;
        params.spatial = true;
        params.position = position;
        params.min_distance = 100.0f;
        params.max_distance = 200.0f;
        params.shape.doppler = 1.0f;
        return params;
    }

    // The frequency of the left channel of @p block, from its rising zero crossings.
    float frequency_of(const std::vector<float>& block)
    {
        std::size_t first = 0;
        std::size_t last = 0;
        std::size_t crossings = 0;
        for (std::size_t i = 1; i < block.size() / k_channels; ++i)
        {
            if (block[(i - 1) * k_channels] < 0.0f && block[i * k_channels] >= 0.0f)
            {
                first = crossings == 0 ? i : first;
                last = i;
                ++crossings;
            }
        }
        REQUIRE(crossings > 2);
        return static_cast<float>(crossings - 1) * k_rate / static_cast<float>(last - first);
    }

    float peak(const std::vector<float>& block, std::size_t channel)
    {
        float value = 0.0f;
        for (std::size_t i = channel; i < block.size(); i += k_channels)
        {
            value = std::max(value, std::abs(block[i]));
        }
        return value;
    }
} // namespace

TEST_CASE("audio spatial: Doppler shifts by the speeds along the line between source and listener")
{
    const core::audio_doppler air{343.0f, 1.0f};
    const core::math::vec3 source{0.0f, 10.0f, 0.0f};
    const core::math::vec3 still{};
    // A source coming at the listener at a tenth of the speed of sound, and going away.
    CHECK(core::doppler_ratio(source, {0.0f, -34.3f, 0.0f}, still, still, 1.0f, air) ==
          doctest::Approx(343.0f / (343.0f - 34.3f)));
    CHECK(core::doppler_ratio(source, {0.0f, 34.3f, 0.0f}, still, still, 1.0f, air) ==
          doctest::Approx(343.0f / (343.0f + 34.3f)));
    // A listener going towards the source; a source passing across the line, which shifts nothing.
    CHECK(core::doppler_ratio(source, still, still, {0.0f, 34.3f, 0.0f}, 1.0f, air) ==
          doctest::Approx((343.0f + 34.3f) / 343.0f));
    CHECK(core::doppler_ratio(source, {50.0f, 0.0f, 0.0f}, still, still, 1.0f, air) == doctest::Approx(1.0f));
    // The factor and the world's scale scale the speeds; none, or one place, shifts nothing; a ratio is held.
    CHECK(core::doppler_ratio(source, {0.0f, -34.3f, 0.0f}, still, still, 2.0f, air) ==
          doctest::Approx(343.0f / (343.0f - 68.6f)));
    CHECK(core::doppler_ratio(source, {0.0f, -34.3f, 0.0f}, still, still, 0.0f, air) == 1.0f);
    CHECK(core::doppler_ratio(source, {0.0f, -34.3f, 0.0f}, still, still, 1.0f, {343.0f, 0.0f}) == 1.0f);
    CHECK(core::doppler_ratio(still, {0.0f, -34.3f, 0.0f}, still, still, 1.0f, air) == 1.0f);
    CHECK(core::doppler_ratio(source, {0.0f, -1000.0f, 0.0f}, still, still, 1.0f, air) == core::k_max_doppler_ratio);
    CHECK(core::doppler_ratio(source, {0.0f, 1000.0f, 0.0f}, still, still, 1.0f, air) ==
          doctest::Approx(343.0f / (343.0f + 0.9f * 343.0f)));
}

TEST_CASE("audio spatial: a voice shifts nothing until its Doppler factor is set")
{
    fixture audio;
    core::audio_play_params params = spatial(tone(1000.0f), {0.0f, 50.0f, 0.0f});
    params.shape = core::audio_spatial_shape{};
    params.velocity = {0.0f, -34.3f, 0.0f};
    audio.mixer->set_listener_velocity(audio.listener, {0.0f, 34.3f, 0.0f});
    const core::audio_voice_id voice = audio.mixer->play(params);
    CHECK(audio.mixer->doppler_rate(voice) == 1.0f);
    CHECK(frequency_of(audio.pull(48000)) == doctest::Approx(1000.0f).epsilon(0.002));
}

TEST_CASE("audio spatial: a cone, a spread and the air shape by direction and distance")
{
    core::audio_cone cone;
    cone.inner_angle = core::math::half_pi;
    cone.outer_angle = core::math::pi;
    cone.outer_gain = 0.25f;
    cone.outer_cutoff = 1000.0f;
    const core::math::vec3 facing{0.0f, 1.0f, 0.0f};
    // Within 45 degrees of the facing: full; beyond 90: the outer gain and cutoff; between, eased.
    CHECK(core::cone_filtering(cone, facing, {0.0f, 1.0f, 0.0f}).gain == 1.0f);
    CHECK(core::cone_filtering(cone, facing, {0.0f, 1.0f, 0.0f}).cutoff == doctest::Approx(core::k_audio_open_cutoff));
    CHECK(core::cone_filtering(cone, facing, {0.0f, -1.0f, 0.0f}).gain == doctest::Approx(0.25f));
    CHECK(core::cone_filtering(cone, facing, {0.0f, -1.0f, 0.0f}).cutoff == doctest::Approx(1000.0f));
    const float halfway = std::cos(core::math::pi * 3.0f / 8.0f);
    const core::audio_filtering between =
        core::cone_filtering(cone, facing, {std::sqrt(1.0f - halfway * halfway), halfway, 0.0f});
    CHECK(between.gain == doctest::Approx(0.625f));
    CHECK(between.cutoff == doctest::Approx(std::sqrt(1000.0f * core::k_audio_open_cutoff)).epsilon(0.001));
    // No facing, or a cone all around, shapes nothing.
    CHECK(core::cone_filtering(cone, {}, {0.0f, -1.0f, 0.0f}).gain == 1.0f);
    CHECK(core::cone_filtering(core::audio_cone{}, facing, {0.0f, -1.0f, 0.0f}).gain == 1.0f);

    CHECK(core::spread_width(0.0f, 1.0f) == 0.0f);
    CHECK(core::spread_width(2.0f, 1.0f) == 1.0f);
    CHECK(core::spread_width(2.0f, 4.0f) == doctest::Approx(1.0f / 3.0f));
    CHECK(core::spread_width(2.0f, 1000.0f) < 0.01f);

    core::audio_air_absorption air;
    CHECK(core::air_cutoff(air, 1000.0f) == core::k_audio_open_cutoff);
    air.cutoff = 2000.0f;
    air.curve.min_distance = 0.0f;
    air.curve.max_distance = 100.0f;
    CHECK(core::air_cutoff(air, 0.0f) == doctest::Approx(core::k_audio_open_cutoff));
    CHECK(core::air_cutoff(air, 100.0f) == doctest::Approx(2000.0f));
    CHECK(core::air_cutoff(air, 50.0f) ==
          doctest::Approx(std::sqrt(2000.0f * core::k_audio_open_cutoff)).epsilon(0.001));
}

TEST_CASE("audio spatial: an approaching source plays above its pitch and a receding one below, by the ratio")
{
    const auto heard = [](float speed_towards)
    {
        fixture audio;
        core::audio_play_params params = spatial(tone(1000.0f), {0.0f, 50.0f, 0.0f});
        params.velocity = {0.0f, -speed_towards, 0.0f};
        const core::audio_voice_id voice = audio.mixer->play(params);
        const float rate = audio.mixer->doppler_rate(voice);
        return std::pair{frequency_of(audio.pull(48000)), rate};
    };
    const auto [approaching, approaching_rate] = heard(34.3f);
    const auto [receding, receding_rate] = heard(-34.3f);
    const auto [still, still_rate] = heard(0.0f);
    CHECK(still == doctest::Approx(1000.0f).epsilon(0.002));
    CHECK(still_rate == 1.0f);
    CHECK(approaching_rate == doctest::Approx(343.0f / (343.0f - 34.3f)));
    CHECK(receding_rate == doctest::Approx(343.0f / (343.0f + 34.3f)));
    CHECK(approaching == doctest::Approx(1000.0f * approaching_rate).epsilon(0.002));
    CHECK(receding == doctest::Approx(1000.0f * receding_rate).epsilon(0.002));
}

TEST_CASE("audio spatial: a listener moving, the world's scale and a change of speed shift a voice")
{
    fixture audio;
    const core::audio_voice_id voice = audio.mixer->play(spatial(tone(1000.0f), {0.0f, 50.0f, 0.0f}));
    audio.mixer->set_listener_velocity(audio.listener, {0.0f, 34.3f, 0.0f});
    CHECK(audio.mixer->doppler_rate(voice) == doctest::Approx(1.1f));
    // The rate eases to the new ratio over a few blocks rather than jumping.
    audio.pull(core::audio::k_block_frames);
    audio.pull(24000);
    CHECK(frequency_of(audio.pull(24000)) == doctest::Approx(1100.0f).epsilon(0.003));

    audio.mixer->set_doppler({343.0f, 0.0f});
    CHECK(audio.mixer->doppler_rate(voice) == 1.0f);
    audio.pull(24000);
    CHECK(frequency_of(audio.pull(24000)) == doctest::Approx(1000.0f).epsilon(0.003));

    // A voice that is not spatial is never shifted.
    audio.mixer->set_doppler({343.0f, 1.0f});
    core::audio_play_params flat;
    flat.clip = tone(1000.0f);
    flat.loop = true;
    flat.velocity = {0.0f, -100.0f, 0.0f};
    flat.shape.doppler = 1.0f;
    CHECK(audio.mixer->doppler_rate(audio.mixer->play(flat)) == 1.0f);
}

TEST_CASE("audio spatial: a listener behind a source's cone hears its outer gain")
{
    const auto level = [](const core::math::vec3& facing)
    {
        fixture audio;
        core::audio_play_params params = spatial(tone(0.0f, 4096), {0.0f, 10.0f, 0.0f});
        params.direction = facing;
        params.shape.cone.inner_angle = core::math::half_pi;
        params.shape.cone.outer_angle = core::math::pi;
        params.shape.cone.outer_gain = 0.25f;
        audio.mixer->play(params);
        return peak(audio.pull(core::audio::k_block_frames * 4), 0);
    };
    const float facing_listener = level({0.0f, -1.0f, 0.0f});
    CHECK(facing_listener == doctest::Approx(0.5f));
    CHECK(level({0.0f, 1.0f, 0.0f}) == doctest::Approx(0.25f * facing_listener));
    CHECK(level({}) == doctest::Approx(facing_listener));

    // Turning away eases the gain down, with the outer cutoff muffling the voice too.
    fixture audio;
    core::audio_play_params params = spatial(tone(0.0f, 4096), {0.0f, 10.0f, 0.0f});
    params.direction = {0.0f, -1.0f, 0.0f};
    params.shape.cone.inner_angle = core::math::half_pi;
    params.shape.cone.outer_angle = core::math::pi;
    params.shape.cone.outer_cutoff = 500.0f;
    const core::audio_voice_id voice = audio.mixer->play(params);
    CHECK(peak(audio.pull(core::audio::k_block_frames), 0) == doctest::Approx(0.5f));
    audio.mixer->set_motion(voice, {}, {0.0f, 1.0f, 0.0f});
    audio.pull(24000);
    CHECK(peak(audio.pull(core::audio::k_block_frames), 0) < 0.05f);
}

TEST_CASE("audio spatial: a listener inside a spread source hears it on both channels")
{
    const auto channels = [](float radius)
    {
        fixture audio;
        core::audio_play_params params = spatial(tone(0.0f, 4096), {10.0f, 0.0f, 0.0f});
        params.shape.spread = radius;
        audio.mixer->play(params);
        const std::vector<float> block = audio.pull(core::audio::k_block_frames);
        return std::pair{peak(block, 0), peak(block, 1)};
    };
    // A point hard right plays on the right alone.
    const auto [point_left, point_right] = channels(0.0f);
    CHECK(point_left == 0.0f);
    CHECK(point_right == doctest::Approx(0.5f));
    // Inside its radius it plays the same on both.
    const auto [inside_left, inside_right] = channels(20.0f);
    CHECK(inside_left == doctest::Approx(0.5f));
    CHECK(inside_right == doctest::Approx(0.5f));
    // From outside it, part of the way.
    const auto [outside_left, outside_right] = channels(5.0f);
    CHECK(outside_left > 0.0f);
    CHECK(outside_left < outside_right);
}

TEST_CASE("audio spatial: the air muffles a distant voice and leaves a near one open")
{
    const auto level = [](float distance)
    {
        fixture audio;
        core::audio_play_params params = spatial(tone(0.0f, 4096), {0.0f, distance, 0.0f});
        params.shape.air.cutoff = 500.0f;
        params.shape.air.curve.min_distance = 0.0f;
        params.shape.air.curve.max_distance = 50.0f;
        audio.mixer->play(params);
        audio.pull(core::audio::k_block_frames);
        return peak(audio.pull(core::audio::k_block_frames), 0);
    };
    CHECK(level(0.001f) == doctest::Approx(0.5f).epsilon(0.01));
    CHECK(level(50.0f) < 0.05f);
}
