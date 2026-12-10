// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <complex>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <random>
#include <string>
#include <utility>
#include <vector>

#include <core/audio/audio.hpp>
#include <core/audio/audio_backend.hpp>
#include <core/audio/audio_clip.hpp>
#include <core/audio/audio_convolution.hpp>
#include <core/audio/audio_effects.hpp>
#include <core/audio/audio_fft.hpp>

// The real FFT, impulse responses and the convolution reverb: against a direct DFT and a direct convolution.
namespace
{
    constexpr std::uint32_t k_rate = 48000;
    constexpr std::size_t k_block = core::audio_impulse_response::k_partition_frames;

    std::vector<float> noise(std::size_t count, unsigned seed)
    {
        std::mt19937 random{seed};
        std::uniform_real_distribution<float> uniform{-1.0f, 1.0f};
        std::vector<float> values(count);
        for (float& value : values)
        {
            value = uniform(random);
        }
        return values;
    }

    // Interleaved stereo frames of a decaying noise, a room's response, its right channel another noise's.
    std::vector<float> decaying_noise(std::size_t frames, unsigned seed)
    {
        std::vector<float> samples = noise(frames * 2, seed);
        for (std::size_t frame = 0; frame < frames; ++frame)
        {
            const float decay = std::exp(-4.0f * static_cast<float>(frame) / static_cast<float>(frames));
            samples[frame * 2 + 0] *= decay;
            samples[frame * 2 + 1] *= decay;
        }
        return samples;
    }

    std::shared_ptr<const core::audio_impulse_response> response_of(const std::vector<float>& stereo,
                                                                    std::uint32_t channels)
    {
        return std::make_shared<core::audio_impulse_response>(stereo.data(), stereo.size() / 2, k_rate, channels);
    }

    // A convolution effect of @p response alone, dry @p dry, after @p pre_delay seconds.
    core::audio_effect_params
    convolution(std::shared_ptr<const core::audio_impulse_response> response, float dry = 0.0f, float pre_delay = 0.0f)
    {
        core::audio_effect_params params;
        params.type = core::audio_effect_type::convolution;
        params.response = std::move(response);
        params.dry_gain = dry;
        params.wet_gain = 1.0f;
        params.pre_delay = pre_delay;
        return params;
    }

    // Runs @p samples (interleaved stereo) through @p effect in calls of the sizes @p chunks names, in turn.
    void run(core::audio_effect& effect, std::vector<float>& samples, const std::vector<std::size_t>& chunks)
    {
        const std::size_t frames = samples.size() / 2;
        std::size_t done = 0;
        std::size_t next = 0;
        while (done < frames)
        {
            const std::size_t size = std::min(chunks[next % chunks.size()], frames - done);
            effect.process(samples.data() + done * 2, size);
            done += size;
            ++next;
        }
    }

    // Channel @p channel of @p input (interleaved stereo) convolved with @p response's, directly.
    std::vector<float>
    direct(const std::vector<float>& input, const core::audio_impulse_response& response, int channel)
    {
        const std::size_t frames = input.size() / 2;
        std::vector<float> out(frames, 0.0f);
        for (std::size_t t = 0; t < frames; ++t)
        {
            double sum = 0.0;
            const std::size_t taps = std::min(response.frames(), t + 1);
            for (std::size_t k = 0; k < taps; ++k)
            {
                sum += static_cast<double>(response.sample(static_cast<std::uint32_t>(channel), k)) *
                       static_cast<double>(input[(t - k) * 2 + static_cast<std::size_t>(channel)]);
            }
            out[t] = static_cast<float>(sum);
        }
        return out;
    }

    float largest_difference(const std::vector<float>& output, const std::vector<float>& expected, int channel)
    {
        float most = 0.0f;
        for (std::size_t t = 0; t < expected.size(); ++t)
        {
            most = std::max(most, std::abs(output[t * 2 + static_cast<std::size_t>(channel)] - expected[t]));
        }
        return most;
    }
} // namespace

TEST_CASE("audio fft: the forward transform is the DFT, and the inverse takes it back")
{
    for (const std::size_t size : {std::size_t{4}, std::size_t{16}, std::size_t{512}})
    {
        core::real_fft fft{size};
        REQUIRE(fft.bins() == size / 2 + 1);
        const std::vector<float> signal = noise(size, static_cast<unsigned>(size));
        std::vector<std::complex<float>> spectrum(fft.bins());
        fft.forward(signal.data(), spectrum.data());
        for (std::size_t bin = 0; bin < fft.bins(); ++bin)
        {
            std::complex<double> expected{};
            for (std::size_t n = 0; n < size; ++n)
            {
                const double angle =
                    -2.0 * 3.14159265358979323846 * static_cast<double>(bin * n) / static_cast<double>(size);
                expected += static_cast<double>(signal[n]) * std::complex<double>{std::cos(angle), std::sin(angle)};
            }
            CHECK(spectrum[bin].real() == doctest::Approx(expected.real()).epsilon(1e-4).scale(1.0));
            CHECK(spectrum[bin].imag() == doctest::Approx(expected.imag()).epsilon(1e-4).scale(1.0));
        }
        std::vector<float> back(size);
        fft.inverse(spectrum.data(), back.data());
        for (std::size_t n = 0; n < size; ++n)
        {
            CHECK(back[n] == doctest::Approx(signal[n]).epsilon(1e-5).scale(1.0));
        }
    }
    CHECK_THROWS(core::real_fft{12});
    CHECK_THROWS(core::real_fft{2});
}

TEST_CASE("audio impulse response: trimmed past its tail and normalised to unit energy")
{
    std::vector<float> stereo(4000 * 2, 0.0f);
    stereo[0] = 0.5f;
    stereo[2] = 0.25f;
    stereo[3000 * 2] = 1e-6f; // below the trim level against the peak
    const core::audio_impulse_response mono{stereo.data(), 4000, k_rate, 1};
    CHECK(mono.channels() == 1);
    CHECK(mono.frames() == 2);
    CHECK(mono.partitions() == 1);
    const float scale = 1.0f / std::sqrt(0.5f * 0.5f + 0.25f * 0.25f);
    CHECK(mono.sample(0, 0) == doctest::Approx(0.5f * scale));
    CHECK(mono.sample(1, 1) == doctest::Approx(0.25f * scale));
    CHECK(mono.sample(0, 2) == 0.0f);

    // A response longer than the longest kept is cut there.
    const auto longest = static_cast<std::size_t>(core::audio_impulse_response::k_max_seconds * k_rate);
    const std::vector<float> long_noise = noise((longest + 1000) * 2, 7);
    const core::audio_impulse_response cut{long_noise.data(), longest + 1000, k_rate, 2};
    CHECK(cut.frames() == longest);

    // A silent clip makes no response.
    core::audio_clip silent;
    silent.frame_count = 100;
    silent.samples.assign(200, 0.0f);
    CHECK(core::make_impulse_response(silent, k_rate) == nullptr);
}

TEST_CASE("audio convolution: a unit impulse through the effect returns the response")
{
    const std::vector<float> room = decaying_noise(3000, 1);
    const auto response = response_of(room, 2);
    core::audio_effect effect{convolution(response), k_rate};
    std::vector<float> samples(4000 * 2, 0.0f);
    samples[0] = 1.0f;
    samples[1] = 1.0f;
    run(effect, samples, {k_block});
    float most = 0.0f;
    for (std::size_t frame = 0; frame < 4000; ++frame)
    {
        most = std::max(most, std::abs(samples[frame * 2 + 0] - response->sample(0, frame)));
        most = std::max(most, std::abs(samples[frame * 2 + 1] - response->sample(1, frame)));
    }
    CHECK(most < 1e-5f);
}

TEST_CASE("audio convolution: a response of a single impulse returns the input delayed by the pre-delay")
{
    std::vector<float> impulse(10 * 2, 0.0f);
    impulse[0] = 0.3f;
    const auto response = response_of(impulse, 1);
    REQUIRE(response->frames() == 1);
    REQUIRE(response->sample(0, 0) == doctest::Approx(1.0f));

    const float pre_delay = 0.01f;
    const auto delay = static_cast<std::size_t>(pre_delay * static_cast<float>(k_rate));
    core::audio_effect effect{convolution(response, 0.0f, pre_delay), k_rate};
    const std::vector<float> input = noise(3000 * 2, 2);
    std::vector<float> samples = input;
    run(effect, samples, {k_block, 100, 37});
    float most = 0.0f;
    for (std::size_t frame = 0; frame < 3000; ++frame)
    {
        for (std::size_t channel = 0; channel < 2; ++channel)
        {
            const float expected = frame >= delay ? input[(frame - delay) * 2 + channel] : 0.0f;
            most = std::max(most, std::abs(samples[frame * 2 + channel] - expected));
        }
    }
    CHECK(most < 1e-5f);
}

TEST_CASE("audio convolution: across partition boundaries the output is a direct convolution, any calls' sizes")
{
    const std::vector<float> room = decaying_noise(2000, 3);
    const auto response = response_of(room, 2);
    const std::vector<float> input = noise(5000 * 2, 4);
    const std::vector<float> left = direct(input, *response, 0);
    const std::vector<float> right = direct(input, *response, 1);
    for (const std::vector<std::size_t>& chunks :
         std::vector<std::vector<std::size_t>>{{k_block}, {1}, {100, 256, 37, 300}, {k_block * 3}, {255, 257}})
    {
        core::audio_effect effect{convolution(response), k_rate};
        std::vector<float> samples = input;
        run(effect, samples, chunks);
        CHECK(largest_difference(samples, left, 0) < 1e-3f);
        CHECK(largest_difference(samples, right, 1) < 1e-3f);
    }

    // The dry input adds as it is.
    core::audio_effect wet_and_dry{convolution(response, 0.5f), k_rate};
    std::vector<float> samples = input;
    run(wet_and_dry, samples, {k_block});
    float most = 0.0f;
    for (std::size_t t = 0; t < left.size(); ++t)
    {
        most = std::max(most, std::abs(samples[t * 2] - (left[t] + 0.5f * input[t * 2])));
    }
    CHECK(most < 1e-3f);
}

TEST_CASE("audio convolution: replacing the second response leaves the first one's tail as it was")
{
    const auto first = response_of(decaying_noise(1500, 5), 2);
    const auto second = response_of(decaying_noise(900, 6), 1);
    const auto third = response_of(decaying_noise(1200, 8), 2);
    const std::vector<float> input = noise(6000 * 2, 9);

    // The first response alone.
    core::audio_effect alone{convolution(first), k_rate};
    std::vector<float> expected = input;
    run(alone, expected, {k_block});

    // Beside a second response at no gain, replaced part way, as the mixer's thread replaces it.
    core::audio_effect_params params = convolution(first);
    params.second_response = second;
    params.second_wet_gain = 0.0f;
    core::audio_effect pair{params, k_rate};
    std::vector<float> start(input.begin(), input.begin() + 3000 * 2);
    run(pair, start, {100});
    core::audio_effect_params swapped = params;
    swapped.response = nullptr;
    swapped.second_response = nullptr;
    pair.set_mix_params(swapped, first.get(), third.get());
    std::vector<float> rest(input.begin() + 3000 * 2, input.end());
    run(pair, rest, {100});
    float most = 0.0f;
    for (std::size_t t = 0; t < 3000; ++t)
    {
        most = std::max(most, std::abs(start[t * 2] - expected[t * 2]));
        most = std::max(most, std::abs(rest[t * 2] - expected[(3000 + t) * 2]));
    }
    CHECK(most < 1e-3f);

    // Its gain brings the third response in, played from the same history.
    swapped.second_wet_gain = 1.0f;
    pair.set_mix_params(swapped, first.get(), third.get());
    std::vector<float> more = noise(512 * 2, 10);
    run(pair, more, {k_block});
    CHECK(pair.params().second_wet_gain == 1.0f);
}

namespace
{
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
} // namespace

TEST_CASE("audio convolution: on a bus, the mixer plays a response, and a replaced one lives until the mix lets go")
{
    auto output = std::make_unique<fake_output>();
    const std::shared_ptr<core::audio_output::render_function> render = output->m_render;
    core::audio mixer{std::move(output), nullptr};
    mixer.init();

    // A clip of one frame of 0.5 on both channels: an impulse through the bus.
    auto clip = std::make_shared<core::audio_clip>();
    clip->frame_count = 1;
    clip->samples = {0.5f, 0.5f};
    std::shared_ptr<const core::audio_impulse_response> response = response_of(decaying_noise(600, 11), 2);
    const core::audio_impulse_response* played = response.get();
    const core::audio_effect_id effect = mixer.add_effect(core::audio_buses::effects, convolution(response, 0.0f));
    REQUIRE(effect != 0);
    REQUIRE(mixer.effect_params(effect)->response == response);
    core::audio_play_params params;
    params.clip = clip;
    params.bus = core::audio_buses::effects;
    mixer.play(params);
    mixer.update(0.0);
    std::vector<float> block(1024 * 2, 0.0f);
    (*render)(block.data(), 1024);
    for (std::size_t frame = 0; frame < 600; ++frame)
    {
        CHECK(block[frame * 2 + 0] == doctest::Approx(0.5f * played->sample(0, frame)).scale(1.0).epsilon(1e-4));
    }

    // Replaced, the old response stays alive until the mix has applied the change.
    std::weak_ptr<const core::audio_impulse_response> old = response;
    core::audio_effect_params changed = *mixer.effect_params(effect);
    changed.response = response_of(decaying_noise(300, 12), 1);
    response.reset();
    REQUIRE(mixer.set_effect_params(effect, changed));
    mixer.update(0.0);
    CHECK_FALSE(old.expired());
    (*render)(block.data(), 256);
    mixer.update(0.0);
    CHECK(old.expired());
    mixer.quit();
}

TEST_CASE("audio convolution: an impulse response loads from a clip, decoded whole, resampled and cached")
{
    auto output = std::make_unique<fake_output>();
    core::audio mixer{std::move(output), nullptr};
    mixer.init();
    // Long enough a stream threshold would stream it as a clip; a response is decoded whole all the same.
    mixer.set_stream_threshold(0.1);
    const std::filesystem::path path =
        std::filesystem::path{ALPHAENGINE_SOURCE_DIR} / "tests/fixtures/audio/sine_441hz_mono_44k.ogg";
    const std::shared_ptr<const core::audio_impulse_response> response = mixer.load_impulse_response(path);
    REQUIRE(response != nullptr);
    CHECK(response->channels() == 1);
    CHECK(response->sample_rate() == core::audio::k_mixer_sample_rate);
    // Half a second at 44.1 kHz, at 48 kHz.
    CHECK(response->frames() == doctest::Approx(24000.0).epsilon(0.01));
    CHECK(mixer.load_impulse_response(path) == response);
    CHECK(mixer.load_impulse_response(std::filesystem::path{ALPHAENGINE_SOURCE_DIR} /
                                      "tests/fixtures/audio/none.ogg") == nullptr);
    mixer.quit();
}
