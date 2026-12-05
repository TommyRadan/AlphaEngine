// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <core/audio/audio_attenuation.hpp>

#include <algorithm>
#include <cmath>

namespace core
{
    namespace
    {
        struct curve_name
        {
            audio_distance_curve curve;
            std::string_view name;
        };

        constexpr std::array<curve_name, 4> k_curve_names{{
            {audio_distance_curve::linear, "linear"},
            {audio_distance_curve::inverse, "inverse"},
            {audio_distance_curve::exponential, "exponential"},
            {audio_distance_curve::custom, "custom"},
        }};

        // The narrowest gap between the minimum and maximum distance.
        constexpr float k_min_span = 1e-3f;

        float finite_or(float value, float fallback) noexcept
        {
            return std::isfinite(value) ? value : fallback;
        }
    } // namespace

    std::string_view to_string(audio_distance_curve curve) noexcept
    {
        for (const curve_name& entry : k_curve_names)
        {
            if (entry.curve == curve)
            {
                return entry.name;
            }
        }
        return {};
    }

    std::optional<audio_distance_curve> audio_distance_curve_from_string(std::string_view name) noexcept
    {
        for (const curve_name& entry : k_curve_names)
        {
            if (entry.name == name)
            {
                return entry.curve;
            }
        }
        return std::nullopt;
    }

    audio_attenuation sanitize(const audio_attenuation& attenuation) noexcept
    {
        const audio_attenuation defaults;
        audio_attenuation out;
        out.curve = attenuation.curve;
        out.min_distance = std::max(finite_or(attenuation.min_distance, defaults.min_distance), 0.0f);
        out.max_distance =
            std::max(finite_or(attenuation.max_distance, defaults.max_distance), out.min_distance + k_min_span);
        out.rolloff = std::max(finite_or(attenuation.rolloff, defaults.rolloff), 0.0f);
        const std::uint32_t count =
            std::min(attenuation.point_count, static_cast<std::uint32_t>(k_max_audio_curve_points));
        for (std::uint32_t index = 0; index < count; ++index)
        {
            const audio_curve_point& point = attenuation.points[index];
            if (std::isfinite(point.distance) && std::isfinite(point.gain))
            {
                out.points[out.point_count++] = {point.distance, std::max(point.gain, 0.0f)};
            }
        }
        std::stable_sort(out.points.begin(),
                         out.points.begin() + out.point_count,
                         [](const audio_curve_point& a, const audio_curve_point& b)
                         { return a.distance < b.distance; });
        return out;
    }

    float attenuation_gain(const audio_attenuation& attenuation, float distance) noexcept
    {
        const float min_distance = attenuation.min_distance;
        const float max_distance = std::max(attenuation.max_distance, min_distance + k_min_span);
        switch (attenuation.curve)
        {
        case audio_distance_curve::linear:
        {
            const float t = std::clamp((distance - min_distance) / (max_distance - min_distance), 0.0f, 1.0f);
            return std::pow(1.0f - t, attenuation.rolloff);
        }
        case audio_distance_curve::inverse:
        {
            const float held = std::clamp(distance, min_distance, max_distance);
            const float reference = std::max(min_distance, k_min_span);
            return reference / (reference + attenuation.rolloff * (held - min_distance));
        }
        case audio_distance_curve::exponential:
        {
            const float reference = std::max(min_distance, k_min_span);
            const float held = std::clamp(distance, reference, std::max(max_distance, reference));
            return std::pow(held / reference, -attenuation.rolloff);
        }
        case audio_distance_curve::custom:
        {
            const std::uint32_t count =
                std::min(attenuation.point_count, static_cast<std::uint32_t>(k_max_audio_curve_points));
            if (count == 0)
            {
                return 1.0f;
            }
            const audio_curve_point* points = attenuation.points.data();
            if (distance <= points[0].distance)
            {
                return points[0].gain;
            }
            for (std::uint32_t index = 1; index < count; ++index)
            {
                const audio_curve_point& near_point = points[index - 1];
                const audio_curve_point& far_point = points[index];
                if (distance <= far_point.distance)
                {
                    const float span = far_point.distance - near_point.distance;
                    const float t = span > 0.0f ? (distance - near_point.distance) / span : 1.0f;
                    return near_point.gain + (far_point.gain - near_point.gain) * t;
                }
            }
            return points[count - 1].gain;
        }
        }
        return 1.0f;
    }
} // namespace core
