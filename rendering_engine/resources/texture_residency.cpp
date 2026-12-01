// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/resources/texture_residency.hpp>

#include <algorithm>
#include <cstddef>
#include <queue>

#include <assets/ktx2_layout.hpp>

namespace rendering_engine
{
    std::uint32_t wanted_level(const residency_input& texture)
    {
        const std::uint32_t floor_level = std::min(texture.floor_level, texture.level_count - 1);
        if (texture.demand_pixels <= 0.0f)
        {
            return floor_level;
        }
        std::uint32_t level = 0;
        while (level<floor_level&& static_cast<float>(std::max(texture.width >> level, texture.height >> level))>
                   texture.demand_pixels)
        {
            ++level;
        }
        return level;
    }

    std::uint64_t resident_bytes(const residency_input& texture, std::uint32_t first_level)
    {
        std::uint64_t total = 0;
        for (std::uint32_t level = first_level; level < texture.level_count; ++level)
        {
            total += assets::rgba8_level_bytes(texture.width, texture.height, level);
        }
        return total;
    }

    std::vector<std::uint32_t> plan_residency(std::span<const residency_input> textures, std::uint64_t budget_bytes)
    {
        std::vector<std::uint32_t> plan(textures.size());
        std::uint64_t total = 0;
        for (std::size_t i = 0; i < textures.size(); ++i)
        {
            plan[i] = wanted_level(textures[i]);
            total += resident_bytes(textures[i], plan[i]);
        }
        if (total <= budget_bytes)
        {
            return plan;
        }

        // The least demanded texture gives up its finest level first; among
        // equal demand, the one whose finest level is larger (the most saved).
        struct candidate
        {
            float demand;
            std::uint64_t saving;
            std::size_t index;
        };
        const auto after = [](const candidate& a, const candidate& b)
        {
            if (a.demand != b.demand)
            {
                return a.demand > b.demand;
            }
            if (a.saving != b.saving)
            {
                return a.saving < b.saving;
            }
            return a.index > b.index;
        };
        std::priority_queue<candidate, std::vector<candidate>, decltype(after)> queue{after};
        const auto push = [&](std::size_t i)
        {
            const residency_input& texture = textures[i];
            const std::uint32_t floor_level = std::min(texture.floor_level, texture.level_count - 1);
            if (plan[i] < floor_level)
            {
                queue.push(
                    {texture.demand_pixels, assets::rgba8_level_bytes(texture.width, texture.height, plan[i]), i});
            }
        };
        for (std::size_t i = 0; i < textures.size(); ++i)
        {
            push(i);
        }
        while (total > budget_bytes && !queue.empty())
        {
            const candidate next = queue.top();
            queue.pop();
            total -= next.saving;
            ++plan[next.index];
            push(next.index);
        }
        return plan;
    }
} // namespace rendering_engine
