// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <core/audio/audio_graph_voice.hpp>

#include <algorithm>
#include <cmath>
#include <utility>

#include <core/audio/audio_clip.hpp>
#include <core/math/constants.hpp>

namespace core
{
    namespace
    {
        constexpr std::size_t k_block = audio_graph_instance::k_block_frames;

        // Whether a trigger input rises through one half between @p previous and @p value.
        bool rises(float previous, float value) noexcept
        {
            return previous <= 0.5f && value > 0.5f;
        }

        float finite_or_zero(float value) noexcept
        {
            return std::isfinite(value) ? value : 0.0f;
        }
    } // namespace

    int audio_graph_program::parameter_index(std::string_view name) const noexcept
    {
        for (std::size_t index = 0; index < parameters.size(); ++index)
        {
            if (parameters[index].name == name)
            {
                return static_cast<int>(index);
            }
        }
        return -1;
    }

    int audio_graph_program::trigger_index(std::string_view name) const noexcept
    {
        for (std::size_t index = 0; index < triggers.size(); ++index)
        {
            if (triggers[index] == name)
            {
                return static_cast<int>(index);
            }
        }
        return -1;
    }

    audio_graph_instance::audio_graph_instance(std::shared_ptr<const audio_graph_program> program,
                                               std::vector<std::shared_ptr<audio_clip>> clips,
                                               std::uint64_t seed)
        : m_program{std::move(program)}, m_clips{std::move(clips)}, m_random{seed * 2 + 1}
    {
        m_registers.assign(static_cast<std::size_t>(m_program->register_count) * k_block, 0.0f);
        m_states.resize(m_program->steps.size());
        for (const audio_graph_parameter& parameter : m_program->parameters)
        {
            m_parameters.push_back(parameter.initial);
        }
        m_parameter_targets = m_parameters;
        m_fired.assign(m_program->triggers.size(), 0);
        m_clips.resize(m_program->clips.size());
        // A delay's ring holds its longest time and a block more, at the rate the mix runs.
        constexpr float k_most_rate = 48000.0f;
        for (const float seconds : m_program->delays)
        {
            m_delays.emplace_back(
                static_cast<std::size_t>(std::ceil(std::max(seconds, 0.0f) * k_most_rate)) + 2 * k_block, 0.0f);
        }
        m_delay_writes.assign(m_delays.size(), 0);
        for (std::size_t index = 0; index < m_program->steps.size(); ++index)
        {
            m_states[index].playing = m_program->steps[index].autoplay;
        }
    }

    void audio_graph_instance::set_parameter(std::size_t index, float value) noexcept
    {
        if (index < m_parameter_targets.size() && std::isfinite(value))
        {
            const audio_graph_parameter& parameter = m_program->parameters[index];
            m_parameter_targets[index] = std::clamp(value, parameter.min, parameter.max);
        }
    }

    float audio_graph_instance::parameter(std::size_t index) const noexcept
    {
        return index < m_parameter_targets.size() ? m_parameter_targets[index] : 0.0f;
    }

    void audio_graph_instance::fire(std::size_t index) noexcept
    {
        if (index < m_fired.size())
        {
            m_fired[index] = 1;
        }
    }

    float audio_graph_instance::input(const audio_graph_operand& operand, std::size_t frame) const noexcept
    {
        return operand.reg == audio_graph_operand::k_constant
                   ? operand.constant
                   : m_registers[static_cast<std::size_t>(operand.reg) * k_block + frame];
    }

    float* audio_graph_instance::output(std::uint16_t reg) noexcept
    {
        return m_registers.data() + static_cast<std::size_t>(reg) * k_block;
    }

    float audio_graph_instance::next_random() noexcept
    {
        // xorshift64*: the same numbers for the same seed on every platform.
        m_random ^= m_random >> 12;
        m_random ^= m_random << 25;
        m_random ^= m_random >> 27;
        const std::uint64_t value = m_random * 2685821657736338717ULL;
        return static_cast<float>(value >> 40) / static_cast<float>(1ULL << 24);
    }

    void audio_graph_instance::render(float* left, float* right, std::size_t frames, float sample_rate) noexcept
    {
        frames = std::min(frames, k_block);
        for (std::size_t index = 0; index < m_program->steps.size(); ++index)
        {
            run(m_program->steps[index], m_states[index], frames, sample_rate);
        }
        for (std::size_t frame = 0; frame < frames; ++frame)
        {
            const float l = finite_or_zero(input(m_program->left, frame));
            left[frame] = l;
            right[frame] = m_program->stereo ? finite_or_zero(input(m_program->right, frame)) : l;
        }
        // What the block read of the parameters and the triggers is spent.
        m_parameters = m_parameter_targets;
        std::fill(m_fired.begin(), m_fired.end(), 0);
    }

    void audio_graph_instance::run(const audio_graph_step& step,
                                   step_state& state,
                                   std::size_t frames,
                                   float sample_rate) noexcept
    {
        const auto& in = step.inputs;
        // A step that writes no register (a delay's write) writes into the discard buffer, which nothing reads.
        float* out = step.outputs[0] != audio_graph_operand::k_constant ? output(step.outputs[0]) : m_discard.data();
        const float dt = 1.0f / sample_rate;
        switch (step.op)
        {
        case audio_graph_op::parameter:
        {
            const float from = m_parameters[step.index];
            const float to = m_parameter_targets[step.index];
            for (std::size_t i = 0; i < frames; ++i)
            {
                out[i] = from + (to - from) * static_cast<float>(i + 1) / static_cast<float>(frames);
            }
            break;
        }
        case audio_graph_op::trigger:
            std::fill(out, out + frames, 0.0f);
            out[0] = m_fired[step.index] != 0 ? 1.0f : 0.0f;
            break;
        case audio_graph_op::clip:
        {
            float* out_right = output(step.outputs[1]);
            const audio_clip* clip = m_clips[step.index].get();
            for (std::size_t i = 0; i < frames; ++i)
            {
                const float trigger = input(in[0], i);
                if (rises(state.last_trigger, trigger))
                {
                    state.cursor = 0.0;
                    state.playing = true;
                }
                state.last_trigger = trigger;
                out[i] = 0.0f;
                out_right[i] = 0.0f;
                if (!state.playing || clip == nullptr || clip->frame_count == 0 || clip->samples.empty())
                {
                    continue;
                }
                const auto base = static_cast<std::size_t>(state.cursor);
                const std::size_t next = base + 1 < clip->frame_count ? base + 1 : (step.loop ? 0 : base);
                const auto frac = static_cast<float>(state.cursor - static_cast<double>(base));
                out[i] = clip->samples[base * 2] + (clip->samples[next * 2] - clip->samples[base * 2]) * frac;
                out_right[i] =
                    clip->samples[base * 2 + 1] + (clip->samples[next * 2 + 1] - clip->samples[base * 2 + 1]) * frac;
                const double rate = std::max(static_cast<double>(input(in[1], i)), 0.0);
                state.cursor += rate * static_cast<double>(clip->sample_rate) / static_cast<double>(sample_rate);
                if (state.cursor >= static_cast<double>(clip->frame_count))
                {
                    if (step.loop)
                    {
                        state.cursor = std::fmod(state.cursor, static_cast<double>(clip->frame_count));
                    }
                    else
                    {
                        state.playing = false;
                    }
                }
            }
            break;
        }
        case audio_graph_op::sine:
        case audio_graph_op::saw:
        case audio_graph_op::square:
        case audio_graph_op::triangle:
            for (std::size_t i = 0; i < frames; ++i)
            {
                const float sync = input(in[2], i);
                if (rises(state.last_trigger, sync))
                {
                    state.phase = 0.0;
                }
                state.last_trigger = sync;
                const auto p = static_cast<float>(state.phase);
                float value = 0.0f;
                switch (step.op)
                {
                case audio_graph_op::sine:
                    value = std::sin(core::math::two_pi * p);
                    break;
                case audio_graph_op::saw:
                    value = 2.0f * p - 1.0f;
                    break;
                case audio_graph_op::square:
                    value = p < 0.5f ? 1.0f : -1.0f;
                    break;
                default:
                    value = p < 0.5f ? 4.0f * p - 1.0f : 3.0f - 4.0f * p;
                    break;
                }
                out[i] = value * input(in[1], i);
                state.phase += static_cast<double>(input(in[0], i)) / static_cast<double>(sample_rate);
                state.phase -= std::floor(state.phase);
            }
            break;
        case audio_graph_op::noise:
            for (std::size_t i = 0; i < frames; ++i)
            {
                out[i] = (2.0f * next_random() - 1.0f) * input(in[0], i);
            }
            break;
        case audio_graph_op::envelope:
            for (std::size_t i = 0; i < frames; ++i)
            {
                const float trigger = input(in[0], i);
                const float release = input(in[1], i);
                const float attack = std::max(input(in[2], i), 0.0f);
                const float decay = std::max(input(in[3], i), 0.0f);
                const float sustain = std::clamp(input(in[4], i), 0.0f, 1.0f);
                const float release_time = std::max(input(in[5], i), 0.0f);
                const float hold = input(in[6], i);
                if (rises(state.last_trigger, trigger))
                {
                    state.stage = 1;
                    state.stage_time = 0.0f;
                    state.release_from = state.level;
                }
                if (rises(state.last_release, release) && state.stage != 0)
                {
                    state.stage = 4;
                    state.stage_time = 0.0f;
                    state.release_from = state.level;
                }
                state.last_trigger = trigger;
                state.last_release = release;
                // Each stage moves the level linearly; one of no time passes at once.
                if (state.stage == 1)
                {
                    state.level = attack > 0.0f
                                      ? state.release_from + (1.0f - state.release_from) * (state.stage_time / attack)
                                      : 1.0f;
                    if (state.stage_time >= attack)
                    {
                        state.level = 1.0f;
                        state.stage = 2;
                        state.stage_time = 0.0f;
                    }
                }
                if (state.stage == 2)
                {
                    state.level =
                        decay > 0.0f ? 1.0f + (sustain - 1.0f) * std::min(state.stage_time / decay, 1.0f) : sustain;
                    if (state.stage_time >= decay)
                    {
                        state.level = sustain;
                        state.stage = 3;
                        state.stage_time = 0.0f;
                    }
                }
                if (state.stage == 3)
                {
                    state.level = sustain;
                    if (hold > 0.0f && state.stage_time >= hold)
                    {
                        state.stage = 4;
                        state.stage_time = 0.0f;
                        state.release_from = sustain;
                    }
                }
                if (state.stage == 4)
                {
                    state.level = release_time > 0.0f
                                      ? state.release_from * (1.0f - std::min(state.stage_time / release_time, 1.0f))
                                      : 0.0f;
                    if (state.stage_time >= release_time)
                    {
                        state.level = 0.0f;
                        state.stage = 0;
                    }
                }
                out[i] = state.level;
                state.stage_time += dt;
            }
            break;
        case audio_graph_op::lowpass:
        case audio_graph_op::highpass:
        case audio_graph_op::bandpass:
        {
            // The RBJ cookbook's biquad, its coefficients from the block's first frame.
            const float cutoff = std::clamp(input(in[1], 0), 10.0f, sample_rate * 0.45f);
            const float q = std::max(input(in[2], 0), 0.05f);
            const float w = core::math::two_pi * cutoff / sample_rate;
            const float alpha = std::sin(w) / (2.0f * q);
            const float cosine = std::cos(w);
            float b0 = 0.0f;
            float b1 = 0.0f;
            float b2 = 0.0f;
            if (step.op == audio_graph_op::lowpass)
            {
                b0 = (1.0f - cosine) * 0.5f;
                b1 = 1.0f - cosine;
                b2 = b0;
            }
            else if (step.op == audio_graph_op::highpass)
            {
                b0 = (1.0f + cosine) * 0.5f;
                b1 = -(1.0f + cosine);
                b2 = b0;
            }
            else
            {
                b0 = alpha;
                b1 = 0.0f;
                b2 = -alpha;
            }
            const float a0 = 1.0f + alpha;
            const float a1 = -2.0f * cosine;
            const float a2 = 1.0f - alpha;
            for (std::size_t i = 0; i < frames; ++i)
            {
                const float x = input(in[0], i);
                const float y = (b0 * x + b1 * state.x1 + b2 * state.x2 - a1 * state.y1 - a2 * state.y2) / a0;
                state.x2 = state.x1;
                state.x1 = x;
                state.y2 = state.y1;
                state.y1 = std::isfinite(y) ? y : 0.0f;
                out[i] = state.y1;
            }
            break;
        }
        case audio_graph_op::delay_read:
        {
            std::vector<float>& ring = m_delays[step.index];
            const std::size_t longest = ring.size() - k_block;
            // At least a block ago, so every frame it reads was written before this block.
            const auto delay = std::clamp(
                static_cast<std::size_t>(std::lround(std::max(input(in[0], 0), 0.0f) * sample_rate)), frames, longest);
            const std::size_t write = m_delay_writes[step.index];
            for (std::size_t i = 0; i < frames; ++i)
            {
                out[i] = ring[(write + i + ring.size() - delay) % ring.size()];
            }
            break;
        }
        case audio_graph_op::delay_write:
        {
            std::vector<float>& ring = m_delays[step.index];
            std::size_t& write = m_delay_writes[step.index];
            for (std::size_t i = 0; i < frames; ++i)
            {
                ring[write] = finite_or_zero(input(in[0], i));
                write = (write + 1) % ring.size();
            }
            break;
        }
        case audio_graph_op::gain:
        case audio_graph_op::multiply:
            for (std::size_t i = 0; i < frames; ++i)
            {
                out[i] = input(in[0], i) * input(in[1], i);
            }
            break;
        case audio_graph_op::add:
            for (std::size_t i = 0; i < frames; ++i)
            {
                out[i] = input(in[0], i) + input(in[1], i);
            }
            break;
        case audio_graph_op::mix:
            for (std::size_t i = 0; i < frames; ++i)
            {
                float sum = 0.0f;
                for (std::size_t k = 0; k < 6; ++k)
                {
                    sum += input(in[k], i);
                }
                out[i] = sum;
            }
            break;
        case audio_graph_op::map_range:
            for (std::size_t i = 0; i < frames; ++i)
            {
                const float in_min = input(in[1], i);
                const float in_max = input(in[2], i);
                const float span = in_max - in_min;
                const float t = span != 0.0f ? (input(in[0], i) - in_min) / span : 0.0f;
                out[i] = input(in[3], i) + (input(in[4], i) - input(in[3], i)) * t;
            }
            break;
        case audio_graph_op::clamp:
            for (std::size_t i = 0; i < frames; ++i)
            {
                const float low = input(in[1], i);
                const float high = std::max(input(in[2], i), low);
                out[i] = std::clamp(input(in[0], i), low, high);
            }
            break;
        case audio_graph_op::random:
            for (std::size_t i = 0; i < frames; ++i)
            {
                const float trigger = input(in[0], i);
                if (!state.drawn || rises(state.last_trigger, trigger))
                {
                    state.held = input(in[1], i) + (input(in[2], i) - input(in[1], i)) * next_random();
                    state.drawn = true;
                }
                state.last_trigger = trigger;
                out[i] = state.held;
            }
            break;
        case audio_graph_op::timer:
            for (std::size_t i = 0; i < frames; ++i)
            {
                const double interval = std::max(static_cast<double>(input(in[0], i)), 0.001);
                out[i] = 0.0f;
                state.elapsed += static_cast<double>(dt);
                if (state.elapsed >= interval)
                {
                    state.elapsed -= interval;
                    out[i] = 1.0f;
                }
            }
            break;
        }
    }
} // namespace core
