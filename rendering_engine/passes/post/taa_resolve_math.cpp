// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/passes/post/taa_resolve_math.hpp>

#include <algorithm>
#include <cmath>

#include <rendering_engine/view_depth.hpp>

namespace rendering_engine
{
    core::math::vec3 rgb_to_ycocg(const core::math::vec3& rgb)
    {
        return {0.25f * rgb.x + 0.5f * rgb.y + 0.25f * rgb.z,
                0.5f * rgb.x - 0.5f * rgb.z,
                -0.25f * rgb.x + 0.5f * rgb.y - 0.25f * rgb.z};
    }

    core::math::vec3 ycocg_to_rgb(const core::math::vec3& ycocg)
    {
        return {ycocg.x + ycocg.y - ycocg.z, ycocg.x + ycocg.z, ycocg.x - ycocg.y - ycocg.z};
    }

    std::array<float, 4> catmull_rom_weights(float t)
    {
        const float t2 = t * t;
        const float t3 = t2 * t;
        return {-0.5f * t3 + t2 - 0.5f * t,
                1.5f * t3 - 2.5f * t2 + 1.0f,
                -1.5f * t3 + 2.0f * t2 + 0.5f * t,
                0.5f * t3 - 0.5f * t2};
    }

    std::size_t closest_depth_texel(const std::array<float, 9>& depths)
    {
        std::size_t closest = 4;
        for (std::size_t i = 0; i < depths.size(); ++i)
        {
            if (depth_is_nearer(depths[i], depths[closest]))
            {
                closest = i;
            }
        }
        return closest;
    }

    colour_box variance_box(std::span<const core::math::vec3> samples, float gamma)
    {
        if (samples.empty())
        {
            return {};
        }
        core::math::vec3 sum{0.0f};
        core::math::vec3 sum_squares{0.0f};
        core::math::vec3 lowest = samples.front();
        core::math::vec3 highest = samples.front();
        for (const core::math::vec3& s : samples)
        {
            sum = sum + s;
            sum_squares = sum_squares + s * s;
            lowest = core::math::vec3{std::min(lowest.x, s.x), std::min(lowest.y, s.y), std::min(lowest.z, s.z)};
            highest = core::math::vec3{std::max(highest.x, s.x), std::max(highest.y, s.y), std::max(highest.z, s.z)};
        }
        const float count = static_cast<float>(samples.size());
        const core::math::vec3 mean = sum * (1.0f / count);
        const core::math::vec3 mean_squares = sum_squares * (1.0f / count);
        const core::math::vec3 sigma{std::sqrt(std::max(mean_squares.x - mean.x * mean.x, 0.0f)),
                                     std::sqrt(std::max(mean_squares.y - mean.y * mean.y, 0.0f)),
                                     std::sqrt(std::max(mean_squares.z - mean.z * mean.z, 0.0f))};
        colour_box box{};
        box.min = core::math::vec3{std::max(mean.x - gamma * sigma.x, lowest.x),
                                   std::max(mean.y - gamma * sigma.y, lowest.y),
                                   std::max(mean.z - gamma * sigma.z, lowest.z)};
        box.max = core::math::vec3{std::min(mean.x + gamma * sigma.x, highest.x),
                                   std::min(mean.y + gamma * sigma.y, highest.y),
                                   std::min(mean.z + gamma * sigma.z, highest.z)};
        return box;
    }

    core::math::vec3 clip_to_box(const core::math::vec3& history, const colour_box& box)
    {
        const core::math::vec3 centre = (box.min + box.max) * 0.5f;
        // The slack keeps a flat axis from dividing by zero, as in the
        // shader. The chroma's is a half float's step of the box's luma, the
        // history's own rounding.
        const float chroma_slack = std::max(box.max.x / 1024.0f, 1e-6f);
        const core::math::vec3 extent =
            (box.max - box.min) * 0.5f + core::math::vec3{1e-6f, chroma_slack, chroma_slack};
        const core::math::vec3 offset = history - centre;
        const float outside =
            std::max({std::fabs(offset.x) / extent.x, std::fabs(offset.y) / extent.y, std::fabs(offset.z) / extent.z});
        if (outside <= 1.0f)
        {
            return history;
        }
        return centre + offset * (1.0f / outside);
    }

    core::math::vec3 resolve_blend(const core::math::vec3& current, const core::math::vec3& history, float feedback)
    {
        const float current_weight = (1.0f - feedback) / (1.0f + rgb_to_ycocg(current).x);
        const float history_weight = feedback / (1.0f + rgb_to_ycocg(history).x);
        return (current * current_weight + history * history_weight) * (1.0f / (current_weight + history_weight));
    }
} // namespace rendering_engine
