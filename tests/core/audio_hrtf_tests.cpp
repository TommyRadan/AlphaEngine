// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <cstddef>
#include <vector>

#include <core/audio/audio_hrtf.hpp>
#include <core/math/constants.hpp>

// The head model on its own: the cues of a direction, and the renderer's response to them.
namespace
{
    constexpr float k_rate = 48000.0f;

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
