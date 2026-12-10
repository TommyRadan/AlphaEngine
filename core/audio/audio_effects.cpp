// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <core/audio/audio_effects.hpp>

#include <algorithm>
#include <cmath>

#include <core/audio/audio_convolution.hpp>
#include <core/math/constants.hpp>

namespace core
{
    namespace
    {
        struct type_name
        {
            audio_effect_type type;
            std::string_view name;
        };

        constexpr std::array<type_name, 8> k_type_names{{
            {audio_effect_type::eq, "eq"},
            {audio_effect_type::low_pass, "low_pass"},
            {audio_effect_type::high_pass, "high_pass"},
            {audio_effect_type::compressor, "compressor"},
            {audio_effect_type::limiter, "limiter"},
            {audio_effect_type::delay, "delay"},
            {audio_effect_type::reverb, "reverb"},
            {audio_effect_type::convolution, "convolution"},
        }};

        // The reverb's line lengths in frames at 44.1 kHz, scaled to the
        // effect's rate: eight combs and four all-passes in series per
        // channel, the right channel's lines a little longer than the left's
        // so the tail comes out wide (the tunings of Jezar's public-domain
        // Freeverb).
        constexpr std::array<std::size_t, 8> k_comb_frames{1116, 1188, 1277, 1356, 1422, 1491, 1557, 1617};
        constexpr std::array<std::size_t, 4> k_all_pass_frames{556, 441, 341, 225};
        constexpr std::size_t k_stereo_spread = 23;
        constexpr float k_reverb_input_gain = 0.015f;
        constexpr float k_reverb_wet_gain = 3.0f;
        constexpr float k_all_pass_feedback = 0.5f;

        // The time a delay's read glides to a new delay time over, in seconds.
        constexpr float k_delay_glide_seconds = 0.05f;

        // The quietest level the dynamics measure, so silence has a decibel value.
        constexpr float k_dynamics_floor = 1e-6f;

        // @p value clamped to [@p low, @p high], or @p fallback when it is not finite.
        float clamp_finite(float value, float low, float high, float fallback) noexcept
        {
            return std::isfinite(value) ? std::clamp(value, low, high) : fallback;
        }

        float db_to_gain(float db) noexcept
        {
            return std::pow(10.0f, db / 20.0f);
        }

        // The share of the way a one-pole follower moves per frame to reach
        // most of a change in @p seconds; 1 (at once) for no time.
        float one_pole(float seconds, std::uint32_t sample_rate) noexcept
        {
            if (!(seconds > 0.0f))
            {
                return 1.0f;
            }
            return 1.0f - std::exp(-1.0f / (seconds * static_cast<float>(sample_rate)));
        }

        std::size_t scaled_frames(std::size_t frames_at_44k, std::uint32_t sample_rate) noexcept
        {
            return std::max<std::size_t>(1, frames_at_44k * sample_rate / 44100);
        }
    } // namespace

    std::string_view to_string(audio_effect_type type) noexcept
    {
        for (const type_name& entry : k_type_names)
        {
            if (entry.type == type)
            {
                return entry.name;
            }
        }
        return {};
    }

    std::optional<audio_effect_type> audio_effect_type_from_string(std::string_view name) noexcept
    {
        for (const type_name& entry : k_type_names)
        {
            if (entry.name == name)
            {
                return entry.type;
            }
        }
        return std::nullopt;
    }

    audio_effect_params sanitize(const audio_effect_params& params, std::uint32_t sample_rate) noexcept
    {
        const audio_effect_params defaults;
        const float nyquist_share = 0.45f * static_cast<float>(sample_rate);
        audio_effect_params out = params;
        out.frequency = clamp_finite(params.frequency, 10.0f, nyquist_share, defaults.frequency);
        out.q = clamp_finite(params.q, 0.1f, 20.0f, defaults.q);
        out.gain_db = clamp_finite(params.gain_db, -24.0f, 24.0f, defaults.gain_db);
        out.threshold_db = clamp_finite(params.threshold_db, -60.0f, 0.0f, defaults.threshold_db);
        out.ratio = clamp_finite(params.ratio, 1.0f, 50.0f, defaults.ratio);
        out.attack = clamp_finite(params.attack, 0.0f, 5.0f, defaults.attack);
        out.release = clamp_finite(params.release, 0.0f, 5.0f, defaults.release);
        out.makeup_db = clamp_finite(params.makeup_db, 0.0f, 24.0f, defaults.makeup_db);
        out.time = clamp_finite(params.time, 0.001f, audio_effect::k_max_delay_seconds, defaults.time);
        out.feedback = clamp_finite(params.feedback, 0.0f, 0.95f, defaults.feedback);
        out.room_size = clamp_finite(params.room_size, 0.0f, 1.0f, defaults.room_size);
        out.damping = clamp_finite(params.damping, 0.0f, 1.0f, defaults.damping);
        out.mix = clamp_finite(params.mix, 0.0f, 1.0f, defaults.mix);
        out.pre_delay =
            clamp_finite(params.pre_delay, 0.0f, audio_convolver::k_max_pre_delay_seconds, defaults.pre_delay);
        out.dry_gain = clamp_finite(params.dry_gain, 0.0f, 4.0f, defaults.dry_gain);
        out.wet_gain = clamp_finite(params.wet_gain, 0.0f, 4.0f, defaults.wet_gain);
        out.second_wet_gain = clamp_finite(params.second_wet_gain, 0.0f, 4.0f, defaults.second_wet_gain);
        return out;
    }

    audio_effect::audio_effect(const audio_effect_params& params,
                               std::uint32_t sample_rate,
                               std::uint32_t channels,
                               std::uint32_t lfe_channel)
        : m_params{sanitize(params, sample_rate)}, m_sample_rate{sample_rate},
          m_channels{std::clamp<std::uint32_t>(channels, 1, k_max_audio_channels)},
          m_lfe_channel{lfe_channel < m_channels ? lfe_channel : k_no_audio_channel}
    {
        if (m_params.type == audio_effect_type::delay)
        {
            const auto frames =
                static_cast<std::size_t>(std::ceil(k_max_delay_seconds * static_cast<float>(sample_rate)));
            m_delay_line.assign((frames + 2) * m_channels, 0.0f);
        }
        else if (m_params.type == audio_effect_type::reverb)
        {
            for (std::size_t channel = 0; channel < m_channels; ++channel)
            {
                // Each channel's lines a little longer than the one before's, so the tails come out apart.
                const std::size_t spread = channel * k_stereo_spread;
                for (std::size_t index = 0; index < k_combs; ++index)
                {
                    m_combs[channel][index].line.assign(scaled_frames(k_comb_frames[index] + spread, sample_rate),
                                                        0.0f);
                }
                for (std::size_t index = 0; index < k_all_passes; ++index)
                {
                    m_all_passes[channel][index].line.assign(
                        scaled_frames(k_all_pass_frames[index] + spread, sample_rate), 0.0f);
                }
            }
        }
        else if (m_params.type == audio_effect_type::convolution)
        {
            m_convolver = std::make_unique<audio_convolver>(sample_rate, m_channels, m_lfe_channel);
            m_convolver->set_response(0, m_params.response.get());
            m_convolver->set_response(1, m_params.second_response.get());
        }
        update_coefficients();
        m_delay_frames = m_params.time * static_cast<float>(m_sample_rate);
        if (m_convolver != nullptr)
        {
            // From silence, at the gains asked for.
            m_convolver->reset();
        }
    }

    audio_effect::~audio_effect() = default;

    void audio_effect::set_params(const audio_effect_params& params) noexcept
    {
        const audio_effect_type type = m_params.type;
        m_params = sanitize(params, m_sample_rate);
        m_params.type = type;
        update_coefficients();
        if (m_convolver != nullptr)
        {
            m_convolver->set_response(0, m_params.response.get());
            m_convolver->set_response(1, m_params.second_response.get());
        }
    }

    void audio_effect::set_mix_params(const audio_effect_params& params,
                                      const audio_impulse_response* response,
                                      const audio_impulse_response* second_response) noexcept
    {
        // The responses the effect holds stay as they are, untouched by the
        // copy, so no reference count changes on this thread.
        std::shared_ptr<const audio_impulse_response> held = std::move(m_params.response);
        std::shared_ptr<const audio_impulse_response> second_held = std::move(m_params.second_response);
        const audio_effect_type type = m_params.type;
        m_params = params;
        m_params.type = type;
        // Nulls before: putting the held responses back releases nothing.
        m_params.response = nullptr;
        m_params.second_response = nullptr;
        m_params.response = std::move(held);
        m_params.second_response = std::move(second_held);
        update_coefficients();
        if (m_convolver != nullptr)
        {
            m_convolver->set_response(0, response);
            m_convolver->set_response(1, second_response);
        }
    }

    void audio_effect::reset() noexcept
    {
        if (m_convolver != nullptr)
        {
            m_convolver->reset();
        }
        m_biquad_state = {};
        m_reduction_db = 0.0f;
        std::fill(m_delay_line.begin(), m_delay_line.end(), 0.0f);
        m_delay_at = 0;
        m_delay_frames = m_params.time * static_cast<float>(m_sample_rate);
        for (std::size_t channel = 0; channel < k_max_audio_channels; ++channel)
        {
            for (comb& line : m_combs[channel])
            {
                std::fill(line.line.begin(), line.line.end(), 0.0f);
                line.at = 0;
                line.filtered = 0.0f;
            }
            for (all_pass& line : m_all_passes[channel])
            {
                std::fill(line.line.begin(), line.line.end(), 0.0f);
                line.at = 0;
            }
        }
    }

    void audio_effect::update_coefficients() noexcept
    {
        if (m_convolver != nullptr)
        {
            m_convolver->set_mix(m_params.dry_gain, m_params.wet_gain, m_params.second_wet_gain, m_params.pre_delay);
        }
        m_attack_coefficient =
            m_params.type == audio_effect_type::limiter ? 1.0f : one_pole(m_params.attack, m_sample_rate);
        m_release_coefficient = one_pole(m_params.release, m_sample_rate);

        if (m_params.type != audio_effect_type::eq && m_params.type != audio_effect_type::low_pass &&
            m_params.type != audio_effect_type::high_pass)
        {
            return;
        }
        // Robert Bristow-Johnson's audio EQ cookbook.
        const float w0 = core::math::two_pi * m_params.frequency / static_cast<float>(m_sample_rate);
        const float cosine = std::cos(w0);
        const float alpha = std::sin(w0) / (2.0f * m_params.q);
        float b0 = 1.0f;
        float b1 = 0.0f;
        float b2 = 0.0f;
        float a0 = 1.0f;
        float a1 = -2.0f * cosine;
        float a2 = 1.0f;
        switch (m_params.type)
        {
        case audio_effect_type::low_pass:
            b0 = (1.0f - cosine) * 0.5f;
            b1 = 1.0f - cosine;
            b2 = b0;
            a0 = 1.0f + alpha;
            a2 = 1.0f - alpha;
            break;
        case audio_effect_type::high_pass:
            b0 = (1.0f + cosine) * 0.5f;
            b1 = -(1.0f + cosine);
            b2 = b0;
            a0 = 1.0f + alpha;
            a2 = 1.0f - alpha;
            break;
        default:
        {
            const float amplitude = std::pow(10.0f, m_params.gain_db / 40.0f);
            b0 = 1.0f + alpha * amplitude;
            b1 = -2.0f * cosine;
            b2 = 1.0f - alpha * amplitude;
            a0 = 1.0f + alpha / amplitude;
            a2 = 1.0f - alpha / amplitude;
            break;
        }
        }
        m_biquad = biquad{b0 / a0, b1 / a0, b2 / a0, a1 / a0, a2 / a0};
    }

    void audio_effect::process(float* samples, std::size_t frame_count) noexcept
    {
        switch (m_params.type)
        {
        case audio_effect_type::eq:
        case audio_effect_type::low_pass:
        case audio_effect_type::high_pass:
            process_biquad(samples, frame_count);
            break;
        case audio_effect_type::compressor:
        case audio_effect_type::limiter:
            process_dynamics(samples, frame_count);
            break;
        case audio_effect_type::delay:
            process_delay(samples, frame_count);
            break;
        case audio_effect_type::reverb:
            process_reverb(samples, frame_count);
            break;
        case audio_effect_type::convolution:
            m_convolver->process(samples, frame_count);
            break;
        }
    }

    void audio_effect::process_biquad(float* samples, std::size_t frame_count) noexcept
    {
        const biquad& c = m_biquad;
        for (std::size_t channel = 0; channel < m_channels; ++channel)
        {
            biquad_state& state = m_biquad_state[channel];
            for (std::size_t frame = 0; frame < frame_count; ++frame)
            {
                float& sample = samples[frame * m_channels + channel];
                const float x = sample;
                const float y = c.b0 * x + state.z1;
                state.z1 = c.b1 * x - c.a1 * y + state.z2;
                state.z2 = c.b2 * x - c.a2 * y;
                sample = y;
            }
        }
    }

    void audio_effect::process_dynamics(float* samples, std::size_t frame_count) noexcept
    {
        const bool limiter = m_params.type == audio_effect_type::limiter;
        const float makeup_db = limiter ? 0.0f : m_params.makeup_db;
        const float slope = limiter ? 1.0f : 1.0f - 1.0f / m_params.ratio;
        const float ceiling = db_to_gain(m_params.threshold_db);
        for (std::size_t frame = 0; frame < frame_count; ++frame)
        {
            float* channels = samples + frame * m_channels;
            // One gain for every channel, from the loudest, so the image holds.
            float level = k_dynamics_floor;
            for (std::size_t channel = 0; channel < m_channels; ++channel)
            {
                level = std::max(level, std::abs(channels[channel]));
            }
            const float over_db = 20.0f * std::log10(level) - m_params.threshold_db;
            const float target_db = over_db > 0.0f ? over_db * slope : 0.0f;
            const float coefficient = target_db > m_reduction_db ? m_attack_coefficient : m_release_coefficient;
            m_reduction_db += (target_db - m_reduction_db) * coefficient;
            const float gain = db_to_gain(makeup_db - m_reduction_db);
            for (std::size_t channel = 0; channel < m_channels; ++channel)
            {
                channels[channel] *= gain;
                if (limiter)
                {
                    // The gain brings the peak to the ceiling; rounding may
                    // leave it a hair above.
                    channels[channel] = std::clamp(channels[channel], -ceiling, ceiling);
                }
            }
        }
    }

    void audio_effect::process_delay(float* samples, std::size_t frame_count) noexcept
    {
        const std::size_t line_frames = m_delay_line.size() / m_channels;
        const float target_frames = m_params.time * static_cast<float>(m_sample_rate);
        const float glide = one_pole(k_delay_glide_seconds, m_sample_rate);
        const float wet = m_params.mix;
        const float dry = 1.0f - m_params.mix;
        for (std::size_t frame = 0; frame < frame_count; ++frame)
        {
            m_delay_frames += (target_frames - m_delay_frames) * glide;
            // The read trails the write by the delay, between two frames.
            const float back = std::clamp(m_delay_frames, 1.0f, static_cast<float>(line_frames - 2));
            const auto whole = static_cast<std::size_t>(back);
            const float fraction = back - static_cast<float>(whole);
            const std::size_t first = (m_delay_at + line_frames - whole) % line_frames;
            const std::size_t second = (first + line_frames - 1) % line_frames;
            for (std::size_t channel = 0; channel < m_channels; ++channel)
            {
                float& sample = samples[frame * m_channels + channel];
                const float newer = m_delay_line[first * m_channels + channel];
                const float older = m_delay_line[second * m_channels + channel];
                const float echo = newer + (older - newer) * fraction;
                m_delay_line[m_delay_at * m_channels + channel] = sample + echo * m_params.feedback;
                sample = sample * dry + echo * wet;
            }
            m_delay_at = (m_delay_at + 1) % line_frames;
        }
    }

    void audio_effect::process_reverb(float* samples, std::size_t frame_count) noexcept
    {
        const float feedback = m_params.room_size * 0.28f + 0.7f;
        const float damping = m_params.damping * 0.4f;
        const float wet = m_params.mix * k_reverb_wet_gain;
        const float dry = 1.0f - m_params.mix;
        // Every channel but the LFE feeds the rooms, scaled so a stereo pair's
        // sum feeds them as it always has.
        const std::size_t fed = m_channels - (m_lfe_channel != k_no_audio_channel ? 1 : 0);
        const float input_gain = k_reverb_input_gain * 2.0f / static_cast<float>(std::max<std::size_t>(fed, 1));
        for (std::size_t frame = 0; frame < frame_count; ++frame)
        {
            float* channels = samples + frame * m_channels;
            float sum = 0.0f;
            for (std::size_t channel = 0; channel < m_channels; ++channel)
            {
                sum += channel != m_lfe_channel ? channels[channel] : 0.0f;
            }
            const float input = sum * input_gain;
            for (std::size_t channel = 0; channel < m_channels; ++channel)
            {
                if (channel == m_lfe_channel)
                {
                    continue;
                }
                float out = 0.0f;
                for (comb& line : m_combs[channel])
                {
                    const float delayed = line.line[line.at];
                    line.filtered = delayed * (1.0f - damping) + line.filtered * damping;
                    line.line[line.at] = input + line.filtered * feedback;
                    line.at = (line.at + 1) % line.line.size();
                    out += delayed;
                }
                for (all_pass& line : m_all_passes[channel])
                {
                    const float delayed = line.line[line.at];
                    line.line[line.at] = out + delayed * k_all_pass_feedback;
                    line.at = (line.at + 1) % line.line.size();
                    out = delayed - out;
                }
                float& sample = channels[channel];
                sample = sample * dry + out * wet;
            }
        }
    }
} // namespace core
