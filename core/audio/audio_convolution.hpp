// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file audio_convolution.hpp
 * @brief Convolution reverb: a measured impulse response (@ref
 *        audio_impulse_response) and the engine that plays sound through
 *        it (@ref audio_convolver), by uniformly partitioned FFT
 *        convolution with partitions of the mix's block.
 */

#pragma once

#include <array>
#include <complex>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include <core/audio/audio_fft.hpp>
#include <core/audio/audio_speakers.hpp>
#include <core/export.hpp>

namespace core
{
    struct audio_clip;

    /**
     * @brief An impulse response ready to convolve with: mono or stereo, at
     *        one sample rate, trimmed and normalised, and cut into partitions
     *        of @ref k_partition_frames frames whose spectra are made once,
     *        here, so the mix only multiplies and adds.
     *
     * Trimming drops the tail once it falls below @ref k_trim_level of the
     * response's peak, and anything past @ref k_max_seconds; normalising
     * scales the response so its louder channel carries unit energy (a
     * single impulse becomes one of 1), which keeps responses of different
     * rooms at like levels. Built on the main thread and never written
     * after, so the mix reads it without a lock.
     */
    class ALPHA_API audio_impulse_response
    {
    public:
        /** @brief The frames of a partition: the mix's block (@c audio::k_block_frames). */
        static constexpr std::size_t k_partition_frames = 256;
        /** @brief The longest response kept, in seconds; longer ones are cut there. */
        static constexpr float k_max_seconds = 6.0f;
        /** @brief The level, against the peak, below which the response's tail is trimmed (-80 dB). */
        static constexpr float k_trim_level = 1e-4f;

        /**
         * @brief A response of @p frames frames of @p samples, interleaved
         *        stereo float at @p sample_rate, of @p channels channels (1:
         *        the left channel is the response; 2: each channel is its
         *        side's), trimmed and normalised.
         */
        audio_impulse_response(const float* samples,
                               std::size_t frames,
                               std::uint32_t sample_rate,
                               std::uint32_t channels);

        /** @brief 1 for a mono response, which both channels play through, or 2. */
        std::uint32_t channels() const noexcept
        {
            return m_channels;
        }

        /** @brief The rate the response was made at. */
        std::uint32_t sample_rate() const noexcept
        {
            return m_sample_rate;
        }

        /** @brief The response's frames after trimming; 0 for a silent one. */
        std::size_t frames() const noexcept
        {
            return m_frames;
        }

        /** @brief The response's partitions: its frames over @ref k_partition_frames, rounded up. */
        std::size_t partitions() const noexcept
        {
            return m_partitions;
        }

        /** @brief Sample @p frame of channel @p channel, normalised; 0 past the end. */
        float sample(std::uint32_t channel, std::size_t frame) const noexcept
        {
            return frame < m_frames ? m_samples[channel % m_channels][frame] : 0.0f;
        }

        /** @brief The time-domain samples of channel @p channel, normalised. */
        const std::vector<float>& samples(std::uint32_t channel) const noexcept
        {
            return m_samples[channel % m_channels];
        }

        /**
         * @brief The spectrum of partition @p partition of channel
         *        @p channel: its frames zero-padded to twice a partition,
         *        @ref k_partition_frames + 1 bins.
         */
        const std::complex<float>* spectrum(std::uint32_t channel, std::size_t partition) const noexcept
        {
            return m_spectra[channel % m_channels].data() + partition * (k_partition_frames + 1);
        }

        /** @brief The VFS key of the file it was read from (@c audio::load_impulse_response); empty for one made in
         * memory. */
        std::string key;

    private:
        std::uint32_t m_channels{1};
        std::uint32_t m_sample_rate{48000};
        std::size_t m_frames{0};
        std::size_t m_partitions{0};
        std::array<std::vector<float>, 2> m_samples;
        std::array<std::vector<std::complex<float>>, 2> m_spectra;
    };

    /**
     * @brief The impulse response @p clip holds, decoded whole, resampled to
     *        @p sample_rate where its own differs; null for a streamed clip
     *        (which holds no samples) or a silent one.
     */
    ALPHA_API std::shared_ptr<audio_impulse_response> make_impulse_response(const audio_clip& clip,
                                                                            std::uint32_t sample_rate);

    /**
     * @brief Plays sound of up to @ref k_max_audio_channels channels through
     *        up to two impulse responses at once,
     *        each at its own gain, so a reverb cross-fades between two rooms
     *        without either losing its tail.
     *
     * Uniformly partitioned overlap-save convolution: each block of
     * @ref audio_impulse_response::k_partition_frames frames of input is
     * transformed once, into a delay line of spectra the two responses
     * share, and each response's output for the next block is the sum of
     * its partitions' spectra times the input's of as many blocks before,
     * transformed back. A whole block handed over at a partition's start
     * comes out at once with no latency; a part of a block (a device asking
     * for fewer frames) takes the first partition directly, sample by
     * sample, and the rest from the spectra, so any size of call gives the
     * same output with no latency either. Since the delay line holds the
     * input's history, not a response's, either response may be replaced
     * while the other plays on.
     *
     * Allocates everything it needs at construction, for responses up to
     * @c audio_impulse_response::k_max_seconds; @ref process allocates
     * nothing and runs on the mixer's thread.
     */
    class ALPHA_API audio_convolver
    {
    public:
        /** @brief The pre-delay a convolver takes at most, in seconds. */
        static constexpr float k_max_pre_delay_seconds = 1.0f;

        /**
         * @brief A convolver at @p sample_rate frames a second on frames of
         *        @p channels channels, with no response: each channel plays
         *        through its side's response (the even channels the left, the
         *        odd ones the right; a mono response for all), but for
         *        @p lfe_channel, which passes as it is.
         */
        explicit audio_convolver(std::uint32_t sample_rate,
                                 std::uint32_t channels = 2,
                                 std::uint32_t lfe_channel = k_no_audio_channel);

        /**
         * @brief Plays through @p response in slot @p slot (0 or 1); null for
         *        none. The convolver does not own it: it must outlive its use
         *        here. A response longer than the convolver holds plays its
         *        first @c k_max_seconds.
         */
        void set_response(std::size_t slot, const audio_impulse_response* response) noexcept;

        /** @brief The response in slot @p slot, or null. */
        const audio_impulse_response* response(std::size_t slot) const noexcept
        {
            return m_responses[slot];
        }

        /**
         * @brief The gains the output takes: the input's (@p dry) and each
         *        slot's response's (@p first_wet, @p second_wet), which the
         *        output glides to over a few milliseconds, and the pre-delay
         *        before the responses, in seconds, which takes effect at once.
         */
        void set_mix(float dry, float first_wet, float second_wet, float pre_delay_seconds) noexcept;

        /** @brief Runs @p frame_count frames of @p samples through, in place: the dry input plus the wet. */
        void process(float* samples, std::size_t frame_count) noexcept;

        /** @brief Forgets the input's history: silence in, silence out from the next frame. */
        void reset() noexcept;

    private:
        static constexpr std::size_t k_block = audio_impulse_response::k_partition_frames;
        static constexpr std::size_t k_bins = k_block + 1;

        // Whether channel @p channel is convolved (not the LFE).
        bool wet_channel(std::size_t channel) const noexcept;
        // One input channel's spectrum delay line slot.
        std::complex<float>* history(std::size_t channel, std::size_t age) noexcept;
        // Transforms channel @p channel's two blocks into the newest slot of its delay line.
        void push_spectra() noexcept;
        // The wet output of slot @p slot for channel @p channel over the
        // block whose input is the newest in the delay line, from partition
        // @p first on, the input @p first blocks back pairing with it, into
        // @p out (k_block frames).
        void wet_block(std::size_t slot, std::size_t channel, std::size_t first, float* out) noexcept;
        // The first partition of slot @p slot, channel @p channel, at the
        // current frame of the block, directly.
        float head(std::size_t slot, std::size_t channel) const noexcept;
        // Runs a whole block at a partition's start.
        void process_block(float* samples) noexcept;
        // Runs one frame of a part of a block.
        void process_frame(float* frame) noexcept;
        // Feeds the next frame of input through the pre-delay, the delayed frame into m_delayed.
        void delay_frame(const float* frame) noexcept;
        // Makes the block filled the block before, for the next.
        void shift_blocks() noexcept;
        // Moves the gains a frame towards their targets.
        void glide() noexcept;

        std::uint32_t m_sample_rate;
        std::uint32_t m_channels;
        std::uint32_t m_lfe_channel;
        real_fft m_fft;
        std::array<const audio_impulse_response*, 2> m_responses{};

        // The delay line of input spectra: per channel, the newest at
        // m_newest, as many valid as m_count, of m_capacity.
        std::array<std::vector<std::complex<float>>, k_max_audio_channels> m_history;
        std::size_t m_capacity{0};
        std::size_t m_newest{0};
        std::size_t m_count{0};

        // Per channel, the block before and the block being filled.
        std::array<std::vector<float>, k_max_audio_channels> m_blocks;
        std::size_t m_position{0};
        // Per slot and channel, the output of the partitions after the first
        // over the block being filled, ready once worked out for it.
        std::array<std::array<std::vector<float>, k_max_audio_channels>, 2> m_tails;
        bool m_tails_ready{false};

        // The pre-delay line, frames of every channel, and the frame it gave last.
        std::vector<float> m_pre_delay_line;
        std::size_t m_pre_delay_capacity{1};
        std::vector<float> m_delayed;
        std::size_t m_pre_delay_at{0};
        std::size_t m_pre_delay_frames{0};

        // The gains, and the targets they glide to.
        float m_dry{1.0f};
        std::array<float, 2> m_wet{1.0f, 1.0f};
        float m_dry_target{1.0f};
        std::array<float, 2> m_wet_target{1.0f, 1.0f};
        float m_glide{1.0f};

        // Scratch for a transform: a spectrum and its samples.
        std::vector<std::complex<float>> m_spectrum;
        std::vector<float> m_time;
        // A whole block's wet output per slot and channel.
        std::array<std::array<std::vector<float>, k_max_audio_channels>, 2> m_wet_out;
    };
} // namespace core
