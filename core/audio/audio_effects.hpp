// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file audio_effects.hpp
 * @brief The DSP effects a mixer bus runs on what it sums: an EQ band, low-
 *        and high-pass filters, a compressor, a limiter, a delay and a reverb.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

#include <core/export.hpp>

namespace core
{
    /** @brief What an @ref audio_effect does to the block it is handed. */
    enum class audio_effect_type : std::uint8_t
    {
        eq,         ///< a peaking band: @c gain_db around @c frequency, @c q wide
        low_pass,   ///< a second-order low-pass at @c frequency, resonance @c q
        high_pass,  ///< a second-order high-pass at @c frequency, resonance @c q
        compressor, ///< turns the level above @c threshold_db down by @c ratio
        limiter,    ///< holds the peak at @c threshold_db, at once, easing back over @c release
        delay,      ///< echoes @c time seconds later, each repeat @c feedback as loud
        reverb,     ///< a room of @c room_size, its tail damped by @c damping
    };

    /** @brief The name of @p type as a script or a file writes it ("low_pass", ...). */
    ALPHA_API std::string_view to_string(audio_effect_type type) noexcept;

    /** @brief The effect type named @p name, or none for a name no type has. */
    ALPHA_API std::optional<audio_effect_type> audio_effect_type_from_string(std::string_view name) noexcept;

    /**
     * @brief The parameters of one effect. Each type reads the fields its
     *        comment names and ignores the rest; @ref sanitize clamps them
     *        to the ranges the effect takes.
     */
    struct audio_effect_params
    {
        audio_effect_type type{audio_effect_type::low_pass};
        float frequency{1000.0f};   ///< eq, low_pass, high_pass: Hz, 10 to 45% of the sample rate
        float q{0.7071f};           ///< eq, low_pass, high_pass: 0.1 to 20; 0.7071 is a flat pass band
        float gain_db{0.0f};        ///< eq: the band's boost (or cut, below 0), -24 to 24 dB
        float threshold_db{-12.0f}; ///< compressor, limiter: dB of full scale, -60 to 0
        float ratio{4.0f};          ///< compressor: input dB per output dB above the threshold, 1 to 50
        float attack{0.01f};        ///< compressor: seconds to reach most of the gain reduction
        float release{0.1f};        ///< compressor, limiter: seconds to give most of it back
        float makeup_db{0.0f};      ///< compressor: gain after the reduction, 0 to 24 dB
        float time{0.25f};          ///< delay: seconds, up to @ref audio_effect::k_max_delay_seconds
        float feedback{0.35f};      ///< delay: each repeat's gain against the one before, 0 to 0.95
        float room_size{0.5f};      ///< reverb: 0 (small) to 1 (large); a larger room rings longer
        float damping{0.5f};        ///< reverb: 0 (bright) to 1 (dull); how fast highs leave the tail
        float mix{0.3f};            ///< delay, reverb: the wet signal's share of the output, 0 to 1
    };

    /** @brief @p params with every field clamped to the range its effect takes at @p sample_rate. */
    ALPHA_API audio_effect_params sanitize(const audio_effect_params& params, std::uint32_t sample_rate) noexcept;

    /**
     * @brief One effect on interleaved stereo float frames, keeping the
     *        state that carries from one block to the next (a filter's
     *        history, an envelope, a delay line, a reverb's tail).
     *
     * Its type is fixed at construction, which allocates what the type
     * needs (a delay line of @ref k_max_delay_seconds, a reverb's comb and
     * all-pass lines), so neither @ref set_params nor @ref process
     * allocates, and both run on the mixer's thread. A parameter change
     * takes effect from the next frame; a delay's time glides to a new
     * value rather than jumping, so it can be animated without clicks.
     */
    class ALPHA_API audio_effect
    {
    public:
        /** @brief The longest delay a delay effect takes, in seconds. */
        static constexpr float k_max_delay_seconds = 2.0f;

        /** @brief An effect of @p params' type, at @p sample_rate frames a second. */
        audio_effect(const audio_effect_params& params, std::uint32_t sample_rate);

        /** @brief The effect's type, the one it was made with. */
        audio_effect_type type() const noexcept
        {
            return m_params.type;
        }

        /** @brief The parameters in effect, as @ref sanitize clamped them. */
        const audio_effect_params& params() const noexcept
        {
            return m_params;
        }

        /** @brief Takes @p params (but for its type, which stays the effect's own), clamped by @ref sanitize. */
        void set_params(const audio_effect_params& params) noexcept;

        /** @brief Runs the effect over @p frame_count stereo frames of @p samples, in place. */
        void process(float* samples, std::size_t frame_count) noexcept;

        /** @brief Forgets every carried state: silence in, silence out from the next frame. */
        void reset() noexcept;

    private:
        // A second-order filter's coefficients, normalised by a0, and one
        // channel's transposed direct form II state.
        struct biquad
        {
            float b0{1.0f};
            float b1{0.0f};
            float b2{0.0f};
            float a1{0.0f};
            float a2{0.0f};
        };
        struct biquad_state
        {
            float z1{0.0f};
            float z2{0.0f};
        };

        // A feedback comb with a one-pole low-pass in its loop, and an
        // all-pass, as the reverb chains them; each holds its own line.
        struct comb
        {
            std::vector<float> line;
            std::size_t at{0};
            float filtered{0.0f};
        };
        struct all_pass
        {
            std::vector<float> line;
            std::size_t at{0};
        };

        static constexpr std::size_t k_combs = 8;
        static constexpr std::size_t k_all_passes = 4;

        void update_coefficients() noexcept;
        void process_biquad(float* samples, std::size_t frame_count) noexcept;
        void process_dynamics(float* samples, std::size_t frame_count) noexcept;
        void process_delay(float* samples, std::size_t frame_count) noexcept;
        void process_reverb(float* samples, std::size_t frame_count) noexcept;

        audio_effect_params m_params;
        std::uint32_t m_sample_rate;

        biquad m_biquad;
        std::array<biquad_state, 2> m_biquad_state{};

        // The gain reduction in dB the compressor or limiter applies now.
        float m_reduction_db{0.0f};
        float m_attack_coefficient{0.0f};
        float m_release_coefficient{0.0f};

        // The delay line, stereo frames, and where the next frame goes; the
        // delay in frames the read follows, gliding to the parameter's.
        std::vector<float> m_delay_line;
        std::size_t m_delay_at{0};
        float m_delay_frames{0.0f};

        // The reverb's combs and all-passes per channel.
        std::array<std::array<comb, k_combs>, 2> m_combs;
        std::array<std::array<all_pass, k_all_passes>, 2> m_all_passes;
    };
} // namespace core
