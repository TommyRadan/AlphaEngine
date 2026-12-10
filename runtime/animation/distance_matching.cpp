// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <runtime/animation/distance_matching.hpp>

#include <algorithm>
#include <cmath>

namespace math = core::math;

namespace runtime::animation
{
    float distance_curve::total() const noexcept
    {
        return distances.empty() ? 0.0f : distances.back();
    }

    float distance_curve::time_at(float distance) const noexcept
    {
        if (times.empty())
        {
            return 0.0f;
        }
        if (!(distance > 0.0f))
        {
            return times.front();
        }
        const auto after = std::lower_bound(distances.begin(), distances.end(), distance);
        if (after == distances.end())
        {
            return times.back();
        }
        const std::size_t i = static_cast<std::size_t>(after - distances.begin());
        if (i == 0)
        {
            return times.front();
        }
        const float from = distances[i - 1];
        const float span = distances[i] - from;
        const float t = span > 1e-9f ? (distance - from) / span : 1.0f;
        return times[i - 1] + (times[i] - times[i - 1]) * t;
    }

    float distance_curve::distance_at(float time) const noexcept
    {
        if (times.empty())
        {
            return 0.0f;
        }
        const auto after = std::lower_bound(times.begin(), times.end(), time);
        if (after == times.begin())
        {
            return distances.front();
        }
        if (after == times.end())
        {
            return distances.back();
        }
        const std::size_t i = static_cast<std::size_t>(after - times.begin());
        const float span = times[i] - times[i - 1];
        const float t = span > 1e-9f ? (time - times[i - 1]) / span : 1.0f;
        return distances[i - 1] + (distances[i] - distances[i - 1]) * t;
    }

    distance_curve
    build_distance_curve(const animation_clip& clip, std::size_t root_joint, const math::vec3& up, float sample_rate)
    {
        distance_curve curve;
        const joint_track* track = nullptr;
        for (const joint_track& candidate : clip.tracks())
        {
            if (candidate.joint == root_joint && !candidate.translation.empty())
            {
                track = &candidate;
                break;
            }
        }
        if (track == nullptr)
        {
            return curve;
        }
        const math::vec3 axis = math::normalize(up);
        const float duration = clip.duration();
        const auto samples =
            std::max<std::size_t>(1, static_cast<std::size_t>(std::ceil(duration * std::max(sample_rate, 1.0f))));
        const auto flat = [&axis](const math::vec3& v) { return v - axis * math::dot(v, axis); };
        math::vec3 last = flat(track->translation.sample(0.0f));
        float travelled = 0.0f;
        curve.times.push_back(0.0f);
        curve.distances.push_back(0.0f);
        for (std::size_t i = 1; i <= samples; ++i)
        {
            const float time = duration * static_cast<float>(i) / static_cast<float>(samples);
            const math::vec3 here = flat(track->translation.sample(time));
            travelled += math::length(here - last);
            last = here;
            curve.times.push_back(time);
            curve.distances.push_back(travelled);
        }
        return curve;
    }
} // namespace runtime::animation
