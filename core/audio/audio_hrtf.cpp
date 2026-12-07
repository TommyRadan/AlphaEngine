// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <core/audio/audio_hrtf.hpp>

#include <algorithm>
#include <cmath>
#include <utility>

#include <core/math/constants.hpp>

namespace core
{
    namespace
    {
        constexpr std::array<std::pair<audio_spatialization, std::string_view>, 2> k_mode_names{{
            {audio_spatialization::panning, "panning"},
            {audio_spatialization::hrtf, "hrtf"},
        }};

        // A direction shorter than this has none; it is taken as straight ahead.
        constexpr float k_degenerate_length = 1e-6f;

        // Brown and Duda's head shadow: the shelf's high-frequency gain is
        // 2 facing the ear, falling to k_shadow_floor at k_shadow_floor_angle
        // from it, and rising a little past that, behind the sphere.
        constexpr float k_shadow_floor = 0.1f;
        constexpr float k_shadow_floor_angle = core::math::pi * 150.0f / 180.0f;

        // The share of the high frequencies the outer ear takes from a sound
        // straight behind the listener, eased in from the side.
        constexpr float k_rear_shadow = 0.5f;

        // Brown and Duda's pinna echoes: each one's gain, and the terms of its
        // delay, A cos(lateral) sin(D (pi / 2 - elevation)) + B, in frames at
        // k_pinna_rate.
        constexpr float k_pinna_rate = 44100.0f;
        constexpr std::array<float, hrtf_cues::k_pinna_echoes> k_echo_gain{0.5f, -1.0f, 0.5f, -0.25f, 0.25f};
        constexpr std::array<float, hrtf_cues::k_pinna_echoes> k_echo_a{1.0f, 5.0f, 5.0f, 5.0f, 5.0f};
        constexpr std::array<float, hrtf_cues::k_pinna_echoes> k_echo_b{2.0f, 4.0f, 7.0f, 11.0f, 13.0f};
        constexpr std::array<float, hrtf_cues::k_pinna_echoes> k_echo_d{1.0f, 0.5f, 0.5f, 0.5f, 0.5f};

        // The longest delay an ear's arrival and a pinna echo each take, in
        // frames: together they stay a frame inside the history, which the
        // interpolated read of the frame before needs.
        constexpr float k_max_arrival = static_cast<float>(hrtf_renderer::k_history_frames) / 2.0f;
        constexpr float k_max_echo = k_max_arrival - 2.0f;

        // When a sound @p angle radians from an ear's axis reaches the ear,
        // in head radii over the speed of sound: along the straight line while
        // the ear faces it, then round the sphere.
        float arrival(float angle) noexcept
        {
            return angle < core::math::half_pi ? 1.0f - std::cos(angle) : 1.0f + (angle - core::math::half_pi);
        }

        // The head shadow's high-frequency gain at an ear @p angle radians from the sound.
        float head_shadow(float angle) noexcept
        {
            return 1.0f + k_shadow_floor / 2.0f +
                   (1.0f - k_shadow_floor / 2.0f) * std::cos(angle / k_shadow_floor_angle * core::math::pi);
        }

        float lerp(float from, float to, float share) noexcept
        {
            return from + (to - from) * share;
        }
    } // namespace

    std::string_view to_string(audio_spatialization mode) noexcept
    {
        for (const auto& [value, name] : k_mode_names)
        {
            if (value == mode)
            {
                return name;
            }
        }
        return "panning";
    }

    std::optional<audio_spatialization> audio_spatialization_from_string(std::string_view name) noexcept
    {
        for (const auto& [value, known] : k_mode_names)
        {
            if (known == name)
            {
                return value;
            }
        }
        return std::nullopt;
    }

    hrtf_cues compute_hrtf_cues(const hrtf_direction& direction, float sample_rate) noexcept
    {
        float right = direction.right;
        float up = direction.up;
        float forward = direction.forward;
        const float length = std::sqrt(right * right + up * up + forward * forward);
        if (length > k_degenerate_length)
        {
            right /= length;
            up /= length;
            forward /= length;
        }
        else
        {
            right = 0.0f;
            up = 0.0f;
            forward = 1.0f;
        }

        hrtf_cues cues;
        const float head_frames = k_hrtf_head_radius / k_hrtf_speed_of_sound * sample_rate;
        const float rear_shadow = 1.0f - k_rear_shadow * std::max(0.0f, -forward);
        for (std::size_t ear = 0; ear < 2; ++ear)
        {
            // The left ear's axis points to the listener's left, the right's to the right.
            const float facing = ear == 0 ? -right : right;
            const float angle = std::acos(std::clamp(facing, -1.0f, 1.0f));
            cues.delay[ear] = head_frames * arrival(angle);
            cues.shadow[ear] = head_shadow(angle) * rear_shadow;
        }

        // The pinna echoes see the direction mirrored to the front: the cosine
        // of its angle out of the median plane, and its elevation round the
        // axis through the ears. A direction along that axis has no
        // elevation, and its cosine of 0 leaves every echo at its least delay.
        const float lateral_cosine = std::sqrt(up * up + forward * forward);
        const float elevation = std::atan2(up, std::abs(forward));
        const float scale = sample_rate / k_pinna_rate;
        for (std::size_t echo = 0; echo < hrtf_cues::k_pinna_echoes; ++echo)
        {
            const float swing =
                k_echo_a[echo] * lateral_cosine * std::sin(k_echo_d[echo] * (core::math::half_pi - elevation));
            cues.echo_delay[echo] = (swing + k_echo_b[echo]) * scale;
        }
        return cues;
    }

    hrtf_renderer::hrtf_renderer(float sample_rate) noexcept
    {
        // Brown and Duda's head shadow, H(s) = (alpha s + beta) / (s + beta)
        // with beta = 2c / a, through the bilinear transform: with k = c / (a
        // rate), H(z) = ((alpha + k) + (k - alpha) z^-1) / ((1 + k) - (1 - k)
        // z^-1). Its pole does not depend on alpha, which moves only the zero.
        m_corner = k_hrtf_speed_of_sound / (k_hrtf_head_radius * std::max(sample_rate, 1.0f));
        m_pole = (1.0f - m_corner) / (1.0f + m_corner);
    }

    void hrtf_renderer::reset() noexcept
    {
        m_history = {};
        m_newest = 0;
        m_fed = 0;
        m_shelf_input = {};
        m_shelf_output = {};
        m_primed = false;
    }

    void hrtf_renderer::begin_block(const hrtf_cues& cues, float gain, std::size_t frame_count) noexcept
    {
        hrtf_cues target = cues;
        for (float& delay : target.delay)
        {
            delay = std::clamp(delay, 0.0f, k_max_arrival);
        }
        for (float& delay : target.echo_delay)
        {
            delay = std::clamp(delay, 0.0f, k_max_echo);
        }
        if (m_primed)
        {
            m_from = m_to;
            m_gain_from = m_gain_to;
        }
        else
        {
            m_from = target;
            m_gain_from = gain;
            m_primed = true;
        }
        m_to = target;
        m_gain_to = gain;
        m_frame_share = 1.0f / static_cast<float>(std::max<std::size_t>(frame_count, 1));
    }

    float hrtf_renderer::read(float delay) const noexcept
    {
        constexpr std::size_t k_mask = k_history_frames - 1;
        const auto whole = static_cast<std::size_t>(delay);
        const float fraction = delay - static_cast<float>(whole);
        // The history is a power of two long, so the unsigned wrap of the
        // subtraction lands on the right slot.
        const float later = m_history[(m_newest - whole) & k_mask];
        const float earlier = m_history[(m_newest - whole - 1) & k_mask];
        return later + (earlier - later) * fraction;
    }

    void hrtf_renderer::render(float input, std::size_t frame, float* out) noexcept
    {
        m_newest = (m_newest + 1) & (k_history_frames - 1);
        m_history[m_newest] = input;
        m_fed = std::min(m_fed + 1, k_history_frames);

        const float share = std::min(static_cast<float>(frame + 1) * m_frame_share, 1.0f);
        const float gain = lerp(m_gain_from, m_gain_to, share);
        std::array<float, hrtf_cues::k_pinna_echoes> echo_delay{};
        for (std::size_t echo = 0; echo < hrtf_cues::k_pinna_echoes; ++echo)
        {
            echo_delay[echo] = lerp(m_from.echo_delay[echo], m_to.echo_delay[echo], share);
        }
        const float normalise = 1.0f / (1.0f + m_corner);
        for (std::size_t ear = 0; ear < 2; ++ear)
        {
            const float delay = lerp(m_from.delay[ear], m_to.delay[ear], share);
            float heard = read(delay);
            for (std::size_t echo = 0; echo < hrtf_cues::k_pinna_echoes; ++echo)
            {
                heard += k_echo_gain[echo] * read(delay + echo_delay[echo]);
            }
            const float shadow = lerp(m_from.shadow[ear], m_to.shadow[ear], share);
            const float shaded = ((shadow + m_corner) * heard + (m_corner - shadow) * m_shelf_input[ear]) * normalise +
                                 m_pole * m_shelf_output[ear];
            m_shelf_input[ear] = heard;
            m_shelf_output[ear] = shaded;
            out[ear] += shaded * gain;
        }
    }
} // namespace core
