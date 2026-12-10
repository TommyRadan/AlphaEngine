// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <core/audio/audio_spatial.hpp>

#include <algorithm>
#include <cmath>

#include <core/math/constants.hpp>
#include <core/math/vec3.hpp>

namespace core
{
    namespace
    {
        constexpr float k_open_cutoff = 20000.0f;
        constexpr float k_lowest_cutoff = 10.0f;
        constexpr float k_degenerate_length = 1e-6f;
        // The most of the speed of sound a speed towards the other end counts for, so the shift stays finite.
        constexpr float k_max_speed_share = 0.9f;

        float finite_or(float value, float fallback) noexcept
        {
            return std::isfinite(value) ? value : fallback;
        }

        float clamp_cutoff(float cutoff) noexcept
        {
            return std::clamp(finite_or(cutoff, k_open_cutoff), k_lowest_cutoff, k_open_cutoff);
        }

        // From open (@p amount 0) to @p closed (@p amount 1), evenly in octaves.
        float blend_cutoff(float closed, float amount) noexcept
        {
            if (amount <= 0.0f)
            {
                return k_open_cutoff;
            }
            const float open_log = std::log(k_open_cutoff);
            return std::exp(open_log + (std::log(clamp_cutoff(closed)) - open_log) * std::min(amount, 1.0f));
        }
    } // namespace

    audio_emitter sanitize(const audio_emitter& emitter) noexcept
    {
        audio_emitter out = emitter;
        out.doppler = std::max(finite_or(emitter.doppler, 1.0f), 0.0f);
        out.spread = std::max(finite_or(emitter.spread, 0.0f), 0.0f);
        out.cone.inner_angle = std::clamp(finite_or(emitter.cone.inner_angle, 360.0f), 0.0f, 360.0f);
        out.cone.outer_angle = std::clamp(finite_or(emitter.cone.outer_angle, 360.0f), 0.0f, 360.0f);
        out.cone.outer_gain = std::clamp(finite_or(emitter.cone.outer_gain, 1.0f), 0.0f, 1.0f);
        out.cone.outer_cutoff = clamp_cutoff(emitter.cone.outer_cutoff);
        out.air.curve = sanitize(emitter.air.curve);
        out.air.cutoff = clamp_cutoff(emitter.air.cutoff);
        return out;
    }

    float doppler_rate(const core::math::vec3& source_position,
                       const core::math::vec3& source_velocity,
                       const core::math::vec3& listener_position,
                       const core::math::vec3& listener_velocity,
                       float factor,
                       const audio_doppler& doppler) noexcept
    {
        const float scale = finite_or(factor, 0.0f) * finite_or(doppler.scale, 0.0f);
        const float speed = finite_or(doppler.speed_of_sound, k_default_speed_of_sound);
        if (!(scale > 0.0f) || !(speed > 0.0f))
        {
            return 1.0f;
        }
        const core::math::vec3 offset = listener_position - source_position;
        const float distance = core::math::length(offset);
        if (!(distance > k_degenerate_length))
        {
            return 1.0f;
        }
        // The line from the source to the listener: the source's speed along
        // it closes the distance, and the listener's along it opens it.
        const core::math::vec3 towards_listener = offset / distance;
        const float limit = speed * k_max_speed_share;
        const float source_speed =
            std::clamp(finite_or(core::math::dot(source_velocity, towards_listener), 0.0f) * scale, -limit, limit);
        const float listener_speed =
            std::clamp(finite_or(-core::math::dot(listener_velocity, towards_listener), 0.0f) * scale, -limit, limit);
        const float rate = (speed + listener_speed) / (speed - source_speed);
        return std::clamp(rate, k_min_doppler_rate, k_max_doppler_rate);
    }

    float
    cone_amount(const audio_cone& cone, const core::math::vec3& forward, const core::math::vec3& to_listener) noexcept
    {
        if (cone.inner_angle >= 360.0f)
        {
            return 0.0f;
        }
        const float forward_length = core::math::length(forward);
        const float listener_length = core::math::length(to_listener);
        if (!(forward_length > k_degenerate_length) || !(listener_length > k_degenerate_length))
        {
            return 0.0f;
        }
        const float cosine =
            std::clamp(core::math::dot(forward, to_listener) / (forward_length * listener_length), -1.0f, 1.0f);
        const float angle = std::acos(cosine) * (360.0f / core::math::two_pi); // degrees off the axis
        const float inner = cone.inner_angle * 0.5f;
        const float outer = std::max(cone.outer_angle, cone.inner_angle) * 0.5f;
        if (angle <= inner)
        {
            return 0.0f;
        }
        if (angle >= outer)
        {
            return 1.0f;
        }
        return (angle - inner) / (outer - inner);
    }

    float cone_gain(const audio_cone& cone, float amount) noexcept
    {
        return 1.0f + (cone.outer_gain - 1.0f) * std::clamp(amount, 0.0f, 1.0f);
    }

    float cone_cutoff(const audio_cone& cone, float amount) noexcept
    {
        return blend_cutoff(cone.outer_cutoff, amount);
    }

    float spread_amount(float radius, float distance) noexcept
    {
        if (!(radius > 0.0f) || !std::isfinite(distance))
        {
            return 0.0f;
        }
        return std::clamp(1.0f - distance / radius, 0.0f, 1.0f);
    }

    float air_absorption_cutoff(const audio_air_absorption& air, float distance) noexcept
    {
        if (!air.enabled)
        {
            return k_open_cutoff;
        }
        const float open = std::clamp(attenuation_gain(air.curve, distance), 0.0f, 1.0f);
        return blend_cutoff(air.cutoff, 1.0f - open);
    }
} // namespace core
