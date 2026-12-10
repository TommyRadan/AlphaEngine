// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <core/audio/audio_convolution.hpp>

#include <algorithm>
#include <cmath>

#include <core/audio/audio_clip.hpp>

namespace core
{
    namespace
    {
        // How long the gains take to glide most of the way to a new value, in seconds.
        constexpr float k_glide_seconds = 0.005f;
    } // namespace

    audio_impulse_response::audio_impulse_response(const float* samples,
                                                   std::size_t frames,
                                                   std::uint32_t sample_rate,
                                                   std::uint32_t channels)
        : m_channels{std::clamp<std::uint32_t>(channels, 1, 2)}, m_sample_rate{sample_rate}
    {
        // The frames up to the last above the trim level, no more than the longest kept.
        float peak = 0.0f;
        for (std::size_t frame = 0; frame < frames; ++frame)
        {
            for (std::uint32_t channel = 0; channel < m_channels; ++channel)
            {
                const float value = samples[frame * 2 + channel];
                peak = std::isfinite(value) ? std::max(peak, std::abs(value)) : peak;
            }
        }
        std::size_t kept = 0;
        if (peak > 0.0f)
        {
            for (std::size_t frame = 0; frame < frames; ++frame)
            {
                for (std::uint32_t channel = 0; channel < m_channels; ++channel)
                {
                    const float value = samples[frame * 2 + channel];
                    if (std::isfinite(value) && std::abs(value) > peak * k_trim_level)
                    {
                        kept = frame + 1;
                    }
                }
            }
        }
        const auto longest = static_cast<std::size_t>(k_max_seconds * static_cast<float>(sample_rate));
        m_frames = std::min(kept, longest);

        // Normalised so the louder channel carries unit energy.
        double loudest = 0.0;
        for (std::uint32_t channel = 0; channel < m_channels; ++channel)
        {
            std::vector<float>& out = m_samples[channel];
            out.resize(m_frames);
            double energy = 0.0;
            for (std::size_t frame = 0; frame < m_frames; ++frame)
            {
                const float value = samples[frame * 2 + channel];
                out[frame] = std::isfinite(value) ? value : 0.0f;
                energy += static_cast<double>(out[frame]) * static_cast<double>(out[frame]);
            }
            loudest = std::max(loudest, energy);
        }
        const float scale = loudest > 0.0 ? static_cast<float>(1.0 / std::sqrt(loudest)) : 0.0f;
        for (std::uint32_t channel = 0; channel < m_channels; ++channel)
        {
            for (float& value : m_samples[channel])
            {
                value *= scale;
            }
        }

        // Each partition's spectrum, zero-padded to twice its length.
        m_partitions = (m_frames + k_partition_frames - 1) / k_partition_frames;
        real_fft fft{k_partition_frames * 2};
        std::vector<float> padded(k_partition_frames * 2);
        for (std::uint32_t channel = 0; channel < m_channels; ++channel)
        {
            std::vector<std::complex<float>>& spectra = m_spectra[channel];
            spectra.resize(m_partitions * (k_partition_frames + 1));
            for (std::size_t partition = 0; partition < m_partitions; ++partition)
            {
                std::fill(padded.begin(), padded.end(), 0.0f);
                const std::size_t start = partition * k_partition_frames;
                const std::size_t count = std::min(k_partition_frames, m_frames - start);
                std::copy_n(m_samples[channel].begin() + static_cast<std::ptrdiff_t>(start), count, padded.begin());
                fft.forward(padded.data(), spectra.data() + partition * (k_partition_frames + 1));
            }
        }
    }

    std::shared_ptr<audio_impulse_response> make_impulse_response(const audio_clip& clip, std::uint32_t sample_rate)
    {
        if (clip.samples.empty() || clip.frame_count == 0 || clip.sample_rate == 0 || clip.channels != 2)
        {
            return nullptr;
        }
        const std::uint32_t channels = clip.source_channels == 1 ? 1 : 2;
        std::shared_ptr<audio_impulse_response> response;
        if (clip.sample_rate == sample_rate)
        {
            response =
                std::make_shared<audio_impulse_response>(clip.samples.data(), clip.frame_count, sample_rate, channels);
        }
        else
        {
            // Resampled linearly to the mix's rate.
            const double step = static_cast<double>(clip.sample_rate) / static_cast<double>(sample_rate);
            const auto frames = static_cast<std::size_t>(static_cast<double>(clip.frame_count) / step);
            std::vector<float> resampled(frames * 2);
            for (std::size_t frame = 0; frame < frames; ++frame)
            {
                const double at = static_cast<double>(frame) * step;
                const auto base = static_cast<std::size_t>(at);
                const std::size_t next = std::min<std::size_t>(base + 1, clip.frame_count - 1);
                const auto share = static_cast<float>(at - static_cast<double>(base));
                for (std::size_t channel = 0; channel < 2; ++channel)
                {
                    const float a = clip.samples[base * 2 + channel];
                    const float b = clip.samples[next * 2 + channel];
                    resampled[frame * 2 + channel] = a + (b - a) * share;
                }
            }
            response = std::make_shared<audio_impulse_response>(resampled.data(), frames, sample_rate, channels);
        }
        return response->frames() > 0 ? response : nullptr;
    }

    audio_convolver::audio_convolver(std::uint32_t sample_rate, std::uint32_t channels, std::uint32_t lfe_channel)
        : m_sample_rate{sample_rate}, m_channels{std::clamp<std::uint32_t>(channels, 1, k_max_audio_channels)},
          m_lfe_channel{lfe_channel}, m_fft{k_block * 2}
    {
        const auto longest =
            static_cast<std::size_t>(audio_impulse_response::k_max_seconds * static_cast<float>(sample_rate));
        m_capacity = std::max<std::size_t>(1, (longest + k_block - 1) / k_block);
        for (std::size_t channel = 0; channel < m_channels; ++channel)
        {
            if (channel == m_lfe_channel)
            {
                continue;
            }
            m_history[channel].assign(m_capacity * k_bins, {});
            m_blocks[channel].assign(k_block * 2, 0.0f);
            for (std::size_t slot = 0; slot < 2; ++slot)
            {
                m_tails[slot][channel].assign(k_block, 0.0f);
                m_wet_out[slot][channel].assign(k_block, 0.0f);
            }
        }
        const auto pre_delay = static_cast<std::size_t>(k_max_pre_delay_seconds * static_cast<float>(sample_rate));
        m_pre_delay_capacity = pre_delay + 1;
        m_pre_delay_line.assign(m_pre_delay_capacity * m_channels, 0.0f);
        m_delayed.assign(m_channels, 0.0f);
        m_spectrum.assign(k_bins, {});
        m_time.assign(k_block * 2, 0.0f);
        m_glide = 1.0f - std::exp(-1.0f / (k_glide_seconds * static_cast<float>(sample_rate)));
    }

    bool audio_convolver::wet_channel(std::size_t channel) const noexcept
    {
        return channel < m_channels && channel != m_lfe_channel;
    }

    void audio_convolver::set_response(std::size_t slot, const audio_impulse_response* response) noexcept
    {
        if (slot < m_responses.size() && m_responses[slot] != response)
        {
            m_responses[slot] = response;
            // The rest of the block's output takes the new response.
            m_tails_ready = false;
        }
    }

    void audio_convolver::set_mix(float dry, float first_wet, float second_wet, float pre_delay_seconds) noexcept
    {
        m_dry_target = dry;
        m_wet_target = {first_wet, second_wet};
        const std::size_t line_frames = m_pre_delay_capacity;
        const float seconds = std::isfinite(pre_delay_seconds) ? std::max(pre_delay_seconds, 0.0f) : 0.0f;
        m_pre_delay_frames = std::min(
            static_cast<std::size_t>(std::lround(seconds * static_cast<float>(m_sample_rate))), line_frames - 1);
    }

    void audio_convolver::reset() noexcept
    {
        for (std::size_t channel = 0; channel < m_channels; ++channel)
        {
            std::fill(m_history[channel].begin(), m_history[channel].end(), std::complex<float>{});
            std::fill(m_blocks[channel].begin(), m_blocks[channel].end(), 0.0f);
        }
        std::fill(m_pre_delay_line.begin(), m_pre_delay_line.end(), 0.0f);
        m_pre_delay_at = 0;
        m_newest = 0;
        m_count = 0;
        m_position = 0;
        m_tails_ready = false;
        m_dry = m_dry_target;
        m_wet = m_wet_target;
    }

    std::complex<float>* audio_convolver::history(std::size_t channel, std::size_t age) noexcept
    {
        return m_history[channel].data() + ((m_newest + m_capacity - age) % m_capacity) * k_bins;
    }

    void audio_convolver::push_spectra() noexcept
    {
        m_newest = (m_newest + 1) % m_capacity;
        m_count = std::min(m_count + 1, m_capacity);
        for (std::size_t channel = 0; channel < m_channels; ++channel)
        {
            if (wet_channel(channel))
            {
                m_fft.forward(m_blocks[channel].data(), history(channel, 0));
            }
        }
    }

    void audio_convolver::wet_block(std::size_t slot, std::size_t channel, std::size_t first, float* out) noexcept
    {
        const audio_impulse_response& response = *m_responses[slot];
        // Each channel plays through its side's response: the even channels the left, the odd ones the right.
        const auto response_channel = static_cast<std::uint32_t>(channel % 2);
        const std::size_t partitions = std::min(response.partitions(), m_capacity);
        std::fill(m_spectrum.begin(), m_spectrum.end(), std::complex<float>{});
        bool any = false;
        for (std::size_t partition = first; partition < partitions; ++partition)
        {
            const std::size_t age = partition - first;
            if (age >= m_count)
            {
                break;
            }
            const std::complex<float>* input = history(channel, age);
            const std::complex<float>* filter = response.spectrum(response_channel, partition);
            for (std::size_t bin = 0; bin < k_bins; ++bin)
            {
                m_spectrum[bin] += input[bin] * filter[bin];
            }
            any = true;
        }
        if (!any)
        {
            std::fill_n(out, k_block, 0.0f);
            return;
        }
        m_fft.inverse(m_spectrum.data(), m_time.data());
        // Overlap-save: the second half is the block's output, the first wrapped round.
        std::copy_n(m_time.begin() + static_cast<std::ptrdiff_t>(k_block), k_block, out);
    }

    float audio_convolver::head(std::size_t slot, std::size_t channel) const noexcept
    {
        const std::vector<float>& taps = m_responses[slot]->samples(static_cast<std::uint32_t>(channel % 2));
        const std::size_t count = std::min(k_block, taps.size());
        const float* input = m_blocks[channel].data() + k_block + m_position;
        float sum = 0.0f;
        for (std::size_t tap = 0; tap < count; ++tap)
        {
            sum += taps[tap] * input[-static_cast<std::ptrdiff_t>(tap)];
        }
        return sum;
    }

    void audio_convolver::delay_frame(const float* frame) noexcept
    {
        const std::size_t line_frames = m_pre_delay_capacity;
        float* written = m_pre_delay_line.data() + m_pre_delay_at * m_channels;
        std::copy_n(frame, m_channels, written);
        const std::size_t read = (m_pre_delay_at + line_frames - m_pre_delay_frames) % line_frames;
        std::copy_n(m_pre_delay_line.data() + read * m_channels, m_channels, m_delayed.data());
        m_pre_delay_at = (m_pre_delay_at + 1) % line_frames;
    }

    void audio_convolver::glide() noexcept
    {
        m_dry += (m_dry_target - m_dry) * m_glide;
        m_wet[0] += (m_wet_target[0] - m_wet[0]) * m_glide;
        m_wet[1] += (m_wet_target[1] - m_wet[1]) * m_glide;
    }

    void audio_convolver::shift_blocks() noexcept
    {
        for (std::size_t channel = 0; channel < m_channels; ++channel)
        {
            if (wet_channel(channel))
            {
                std::copy_n(m_blocks[channel].begin() + static_cast<std::ptrdiff_t>(k_block),
                            k_block,
                            m_blocks[channel].begin());
            }
        }
        m_tails_ready = false;
    }

    void audio_convolver::process_block(float* samples) noexcept
    {
        for (std::size_t frame = 0; frame < k_block; ++frame)
        {
            delay_frame(samples + frame * m_channels);
            for (std::size_t channel = 0; channel < m_channels; ++channel)
            {
                if (wet_channel(channel))
                {
                    m_blocks[channel][k_block + frame] = m_delayed[channel];
                }
            }
        }
        push_spectra();
        for (std::size_t slot = 0; slot < 2; ++slot)
        {
            if (m_responses[slot] == nullptr)
            {
                continue;
            }
            for (std::size_t channel = 0; channel < m_channels; ++channel)
            {
                if (wet_channel(channel))
                {
                    wet_block(slot, channel, 0, m_wet_out[slot][channel].data());
                }
            }
        }
        for (std::size_t frame = 0; frame < k_block; ++frame)
        {
            glide();
            for (std::size_t channel = 0; channel < m_channels; ++channel)
            {
                if (!wet_channel(channel))
                {
                    continue;
                }
                float wet = 0.0f;
                for (std::size_t slot = 0; slot < 2; ++slot)
                {
                    if (m_responses[slot] != nullptr)
                    {
                        wet += m_wet[slot] * m_wet_out[slot][channel][frame];
                    }
                }
                float& sample = samples[frame * m_channels + channel];
                sample = m_dry * sample + wet;
            }
        }
        shift_blocks();
    }

    void audio_convolver::process_frame(float* frame) noexcept
    {
        delay_frame(frame);
        for (std::size_t channel = 0; channel < m_channels; ++channel)
        {
            if (wet_channel(channel))
            {
                m_blocks[channel][k_block + m_position] = m_delayed[channel];
            }
        }
        if (!m_tails_ready)
        {
            // The partitions after the first, over this block, from the
            // blocks before it, which are all in the delay line already.
            for (std::size_t slot = 0; slot < 2; ++slot)
            {
                if (m_responses[slot] == nullptr)
                {
                    continue;
                }
                for (std::size_t channel = 0; channel < m_channels; ++channel)
                {
                    if (wet_channel(channel))
                    {
                        wet_block(slot, channel, 1, m_tails[slot][channel].data());
                    }
                }
            }
            m_tails_ready = true;
        }
        glide();
        for (std::size_t channel = 0; channel < m_channels; ++channel)
        {
            if (!wet_channel(channel))
            {
                continue;
            }
            float wet = 0.0f;
            for (std::size_t slot = 0; slot < 2; ++slot)
            {
                if (m_responses[slot] != nullptr)
                {
                    wet += m_wet[slot] * (m_tails[slot][channel][m_position] + head(slot, channel));
                }
            }
            frame[channel] = m_dry * frame[channel] + wet;
        }
        if (++m_position == k_block)
        {
            push_spectra();
            shift_blocks();
            m_position = 0;
        }
    }

    void audio_convolver::process(float* samples, std::size_t frame_count) noexcept
    {
        std::size_t done = 0;
        while (done < frame_count)
        {
            if (m_position == 0 && frame_count - done >= k_block)
            {
                process_block(samples + done * m_channels);
                done += k_block;
            }
            else
            {
                process_frame(samples + done * m_channels);
                ++done;
            }
        }
    }
} // namespace core
