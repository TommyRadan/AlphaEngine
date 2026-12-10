// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <core/audio/audio_spatial.hpp>

#include <algorithm>
#include <cmath>

#include <core/math/constants.hpp>

namespace core
{
    namespace
    {
        constexpr float k_degenerate = 1.0e-4f;

        // The cutoff @p amount of the way, evenly in octaves, from open to @p cutoff.
        float towards_cutoff(float cutoff, float amount) noexcept
        {
            const float closed =
                std::clamp(std::isfinite(cutoff) ? cutoff : k_audio_open_cutoff, 10.0f, k_audio_open_cutoff);
            const float t = std::clamp(amount, 0.0f, 1.0f);
            return std::exp(std::log(k_audio_open_cutoff) + (std::log(closed) - std::log(k_audio_open_cutoff)) * t);
        }
    } // namespace

    float doppler_ratio(const core::math::vec3& source_position,
                        const core::math::vec3& source_velocity,
                        const core::math::vec3& listener_position,
                        const core::math::vec3& listener_velocity,
                        float factor,
                        const audio_doppler& doppler) noexcept
    {
        const float strength = factor * doppler.scale;
        const float c = doppler.speed_of_sound;
        if (!(strength > 0.0f) || !(c > 0.0f) || !std::isfinite(strength) || !std::isfinite(c))
        {
            return 1.0f;
        }
        const core::math::vec3 offset = listener_position - source_position;
        const float distance = core::math::length(offset);
        if (!(distance > k_degenerate))
        {
            return 1.0f;
        }
        const core::math::vec3 towards = offset / distance;
        const float limit = 0.9f * c;
        const float source_speed = std::clamp(core::math::dot(source_velocity, towards) * strength, -limit, limit);
        const float listener_speed = std::clamp(core::math::dot(listener_velocity, towards) * strength, -limit, limit);
        const float ratio = (c - listener_speed) / (c - source_speed);
        return std::isfinite(ratio) ? std::clamp(ratio, k_min_doppler_ratio, k_max_doppler_ratio) : 1.0f;
    }

    audio_filtering
    cone_filtering(const audio_cone& cone, const core::math::vec3& facing, const core::math::vec3& to_listener) noexcept
    {
        const float inner = std::clamp(cone.inner_angle, 0.0f, core::math::two_pi) * 0.5f;
        const float outer = std::max(std::clamp(cone.outer_angle, 0.0f, core::math::two_pi) * 0.5f, inner);
        if (core::math::length(facing) <= k_degenerate || core::math::length(to_listener) <= k_degenerate ||
            inner >= core::math::pi)
        {
            return {};
        }
        const float cosine =
            std::clamp(core::math::dot(core::math::normalize(facing), core::math::normalize(to_listener)), -1.0f, 1.0f);
        const float angle = std::acos(cosine);
        float outside = 0.0f;
        if (angle >= outer)
        {
            outside = 1.0f;
        }
        else if (angle > inner)
        {
            outside = (angle - inner) / (outer - inner);
        }
        const float outer_gain = std::clamp(std::isfinite(cone.outer_gain) ? cone.outer_gain : 1.0f, 0.0f, 1.0f);
        return {1.0f + (outer_gain - 1.0f) * outside, towards_cutoff(cone.outer_cutoff, outside)};
    }

    float spread_width(float radius, float distance) noexcept
    {
        if (!(radius > 0.0f) || !std::isfinite(radius))
        {
            return 0.0f;
        }
        if (!(distance > radius))
        {
            return 1.0f;
        }
        return 2.0f * std::asin(radius / distance) / core::math::pi;
    }

    float air_cutoff(const audio_air_absorption& air, float distance) noexcept
    {
        if (!(air.cutoff < k_audio_open_cutoff))
        {
            return k_audio_open_cutoff;
        }
        return towards_cutoff(air.cutoff, 1.0f - std::clamp(attenuation_gain(air.curve, distance), 0.0f, 1.0f));
    }
} // namespace core
