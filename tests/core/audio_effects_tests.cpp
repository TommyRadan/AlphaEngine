// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <vector>

#include <core/audio/audio_effects.hpp>
#include <core/math/constants.hpp>

// The effects run on interleaved stereo blocks as the mixer hands them over; each test feeds one a known signal and
// measures what comes out.
namespace
{
    constexpr std::uint32_t k_rate = 48000;
    constexpr std::size_t k_block = 256;

    // @p frames stereo frames of a sine of @p frequency at @p amplitude in both channels.
    std::vector<float> sine(float frequency, float amplitude, std::size_t frames)
    {
        std::vector<float> samples(frames * 2);
        for (std::size_t frame = 0; frame < frames; ++frame)
        {
            const float value =
                amplitude * std::sin(core::math::two_pi * frequency * static_cast<float>(frame) / k_rate);
            samples[frame * 2 + 0] = value;
            samples[frame * 2 + 1] = value;
        }
        return samples;
    }

    // Runs @p effect over @p samples a mixer block at a time.
    void run(core::audio_effect& effect, std::vector<float>& samples)
    {
        const std::size_t frames = samples.size() / 2;
        for (std::size_t done = 0; done < frames; done += k_block)
        {
            effect.process(samples.data() + done * 2, std::min(k_block, frames - done));
        }
    }

    // The RMS of the left channel over the frames from @p from on.
    float rms(const std::vector<float>& samples, std::size_t from)
    {
        double sum = 0.0;
        const std::size_t frames = samples.size() / 2;
        for (std::size_t frame = from; frame < frames; ++frame)
        {
            sum += static_cast<double>(samples[frame * 2]) * samples[frame * 2];
        }
        return static_cast<float>(std::sqrt(sum / static_cast<double>(frames - from)));
    }

    float peak(const std::vector<float>& samples, std::size_t from)
    {
        float value = 0.0f;
        for (std::size_t index = from * 2; index < samples.size(); ++index)
        {
            value = std::max(value, std::abs(samples[index]));
        }
        return value;
    }

    // The gain @p params' effect gives a steady sine of @p frequency, once it has settled.
    float gain_at(const core::audio_effect_params& params, float frequency)
    {
        core::audio_effect effect{params, k_rate};
        std::vector<float> samples = sine(frequency, 0.5f, k_rate / 2);
        run(effect, samples);
        return rms(samples, k_rate / 4) / (0.5f / std::sqrt(2.0f));
    }

    float decibels(float gain)
    {
        return 20.0f * std::log10(gain);
    }
} // namespace

TEST_CASE("audio effects: every type has a name that reads back as the type")
{
    for (const core::audio_effect_type type : {core::audio_effect_type::eq,
                                               core::audio_effect_type::low_pass,
                                               core::audio_effect_type::high_pass,
                                               core::audio_effect_type::compressor,
                                               core::audio_effect_type::limiter,
                                               core::audio_effect_type::delay,
                                               core::audio_effect_type::reverb})
    {
        const auto name = core::to_string(type);
        CHECK_FALSE(name.empty());
        CHECK(core::audio_effect_type_from_string(name) == type);
    }
    CHECK_FALSE(core::audio_effect_type_from_string("chorus").has_value());
}

TEST_CASE("audio effects: parameters are clamped to the ranges the effects take")
{
    core::audio_effect_params params;
    params.frequency = 1.0e6f;
    params.q = 0.0f;
    params.ratio = 0.5f;
    params.time = 10.0f;
    params.feedback = 2.0f;
    params.mix = std::numeric_limits<float>::quiet_NaN();
    const core::audio_effect_params clamped = core::sanitize(params, k_rate);
    CHECK(clamped.frequency == doctest::Approx(0.45f * k_rate));
    CHECK(clamped.q == doctest::Approx(0.1f));
    CHECK(clamped.ratio == doctest::Approx(1.0f));
    CHECK(clamped.time == doctest::Approx(core::audio_effect::k_max_delay_seconds));
    CHECK(clamped.feedback == doctest::Approx(0.95f));
    CHECK(clamped.mix == doctest::Approx(core::audio_effect_params{}.mix));
}

TEST_CASE("audio effects: a low-pass passes what is below its frequency and cuts what is above")
{
    core::audio_effect_params params;
    params.type = core::audio_effect_type::low_pass;
    params.frequency = 1000.0f;
    CHECK(gain_at(params, 100.0f) == doctest::Approx(1.0f).epsilon(0.02));
    CHECK(decibels(gain_at(params, 1000.0f)) == doctest::Approx(-3.0f).epsilon(0.1));
    // Second order: 12 dB an octave, so about -40 dB a decade and more above it.
    CHECK(decibels(gain_at(params, 10000.0f)) < -35.0f);
}

TEST_CASE("audio effects: a high-pass passes what is above its frequency and cuts what is below")
{
    core::audio_effect_params params;
    params.type = core::audio_effect_type::high_pass;
    params.frequency = 1000.0f;
    CHECK(gain_at(params, 10000.0f) == doctest::Approx(1.0f).epsilon(0.02));
    CHECK(decibels(gain_at(params, 100.0f)) < -35.0f);
}

TEST_CASE("audio effects: an EQ band boosts or cuts its frequency and leaves the rest")
{
    core::audio_effect_params params;
    params.type = core::audio_effect_type::eq;
    params.frequency = 1000.0f;
    params.q = 1.0f;
    params.gain_db = 6.0f;
    CHECK(decibels(gain_at(params, 1000.0f)) == doctest::Approx(6.0f).epsilon(0.03));
    CHECK(decibels(gain_at(params, 50.0f)) == doctest::Approx(0.0f).epsilon(0.3));
    params.gain_db = -12.0f;
    CHECK(decibels(gain_at(params, 1000.0f)) == doctest::Approx(-12.0f).epsilon(0.03));
}

TEST_CASE("audio effects: a compressor turns the level above its threshold down by its ratio")
{
    core::audio_effect_params params;
    params.type = core::audio_effect_type::compressor;
    params.threshold_db = -20.0f;
    params.ratio = 4.0f;
    params.attack = 0.001f;
    params.release = 0.05f;
    core::audio_effect effect{params, k_rate};
    // A full-scale square wave: its peak is its level, 0 dB, 20 dB over the threshold.
    std::vector<float> samples(k_rate * 2);
    for (std::size_t frame = 0; frame < k_rate; ++frame)
    {
        const float value = (frame / 50) % 2 == 0 ? 1.0f : -1.0f;
        samples[frame * 2 + 0] = value;
        samples[frame * 2 + 1] = value;
    }
    run(effect, samples);
    // 20 dB over at 4:1 comes out 5 dB over: -15 dB.
    CHECK(decibels(peak(samples, k_rate / 2)) == doctest::Approx(-15.0f).epsilon(0.02));

    // Below the threshold it leaves the signal alone, once its release has passed.
    std::vector<float> quiet = sine(440.0f, 0.05f, k_rate);
    run(effect, quiet);
    CHECK(peak(quiet, k_rate / 2) == doctest::Approx(0.05f).epsilon(0.01));
}

TEST_CASE("audio effects: makeup gain raises a compressor's output")
{
    core::audio_effect_params params;
    params.type = core::audio_effect_type::compressor;
    params.threshold_db = -6.0f;
    params.makeup_db = 6.0f;
    std::vector<float> samples = sine(440.0f, 0.1f, k_rate / 4);
    core::audio_effect effect{params, k_rate};
    run(effect, samples);
    CHECK(decibels(peak(samples, k_rate / 8) / 0.1f) == doctest::Approx(6.0f).epsilon(0.02));
}

TEST_CASE("audio effects: a limiter never lets a peak past its threshold")
{
    core::audio_effect_params params;
    params.type = core::audio_effect_type::limiter;
    params.threshold_db = -6.0f;
    core::audio_effect effect{params, k_rate};
    std::vector<float> samples = sine(220.0f, 1.5f, k_rate / 4);
    // A spike on top, which the limiter has no time to see coming.
    samples[1000 * 2] = 4.0f;
    run(effect, samples);
    const float ceiling = std::pow(10.0f, -6.0f / 20.0f);
    CHECK(peak(samples, 0) <= ceiling);
    CHECK(peak(samples, k_rate / 8) == doctest::Approx(ceiling).epsilon(0.01));
}

TEST_CASE("audio effects: a delay echoes its input after its time, each repeat quieter by its feedback")
{
    core::audio_effect_params params;
    params.type = core::audio_effect_type::delay;
    params.time = 0.1f;
    params.feedback = 0.5f;
    params.mix = 0.5f;
    core::audio_effect effect{params, k_rate};
    std::vector<float> samples(k_rate * 2, 0.0f);
    samples[0] = 1.0f;
    samples[1] = 1.0f;
    run(effect, samples);

    const std::size_t delay = k_rate / 10;
    CHECK(samples[0] == doctest::Approx(0.5f));
    CHECK(samples[delay * 2] == doctest::Approx(0.5f).epsilon(0.01));
    CHECK(samples[delay * 2 * 2] == doctest::Approx(0.25f).epsilon(0.01));
    CHECK(samples[delay * 3 * 2] == doctest::Approx(0.125f).epsilon(0.01));
    // Nothing between the repeats.
    CHECK(std::abs(samples[(delay / 2) * 2]) < 1e-6f);
}

TEST_CASE("audio effects: a delay's time glides to a new value without a jump")
{
    core::audio_effect_params params;
    params.type = core::audio_effect_type::delay;
    params.time = 0.1f;
    params.feedback = 0.0f;
    params.mix = 1.0f;
    core::audio_effect effect{params, k_rate};
    std::vector<float> samples = sine(200.0f, 0.5f, k_rate / 2);
    run(effect, samples);
    // 5400 frames more: half a period of the sine more, so a jump in the read would flip its sign.
    params.time = 0.2125f;
    effect.set_params(params);
    std::vector<float> more = sine(200.0f, 0.5f, k_block);
    effect.process(more.data(), k_block);
    // While the read glides back the echo plays faster, so it moves more from frame to frame than the sine's 0.013,
    // but nowhere near the 0.5 a jump would.
    float largest_step = 0.0f;
    for (std::size_t frame = 1; frame < k_block; ++frame)
    {
        largest_step = std::max(largest_step, std::abs(more[frame * 2] - more[(frame - 1) * 2]));
    }
    CHECK(largest_step < 0.1f);
    CHECK(effect.params().time == doctest::Approx(0.2125f));
}

TEST_CASE("audio effects: a reverb rings on after its input stops, longer in a larger room")
{
    const auto tail = [](float room_size)
    {
        core::audio_effect_params params;
        params.type = core::audio_effect_type::reverb;
        params.room_size = room_size;
        params.mix = 1.0f;
        core::audio_effect effect{params, k_rate};
        std::vector<float> samples = sine(440.0f, 0.5f, k_rate / 10);
        samples.resize(samples.size() + static_cast<std::size_t>(k_rate) * 2, 0.0f);
        run(effect, samples);
        // The level over the second half second after the input stopped.
        return rms(samples, k_rate / 10 + k_rate / 2);
    };
    const float small = tail(0.2f);
    const float large = tail(0.9f);
    CHECK(small > 0.0f);
    CHECK(large > small * 2.0f);
}

TEST_CASE("audio effects: a reverb with no wet share passes its input through")
{
    core::audio_effect_params params;
    params.type = core::audio_effect_type::reverb;
    params.mix = 0.0f;
    core::audio_effect effect{params, k_rate};
    std::vector<float> samples = sine(440.0f, 0.5f, k_rate / 10);
    const std::vector<float> input = samples;
    run(effect, samples);
    CHECK(samples == input);
}

TEST_CASE("audio effects: a reset effect forgets its tail")
{
    core::audio_effect_params params;
    params.type = core::audio_effect_type::reverb;
    params.mix = 1.0f;
    core::audio_effect effect{params, k_rate};
    std::vector<float> samples = sine(440.0f, 0.5f, k_rate / 10);
    run(effect, samples);
    effect.reset();
    std::vector<float> silence(k_block * 2, 0.0f);
    effect.process(silence.data(), k_block);
    CHECK(peak(silence, 0) == 0.0f);
}

TEST_CASE("audio effects: set_params keeps the effect's own type")
{
    core::audio_effect_params params;
    params.type = core::audio_effect_type::low_pass;
    core::audio_effect effect{params, k_rate};
    params.type = core::audio_effect_type::reverb;
    params.frequency = 500.0f;
    effect.set_params(params);
    CHECK(effect.type() == core::audio_effect_type::low_pass);
    CHECK(effect.params().frequency == doctest::Approx(500.0f));
}
