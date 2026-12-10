// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <runtime/ui_navigation.hpp>

#include <algorithm>
#include <cmath>
#include <limits>

namespace runtime
{
    std::optional<std::size_t>
    navigate_rects(std::span<const rendering_engine::ui::rect> rects, std::size_t from, core::math::vec2 direction)
    {
        if (from >= rects.size())
        {
            return std::nullopt;
        }
        const bool horizontal = std::abs(direction.x) >= std::abs(direction.y);
        const float sign = horizontal ? (direction.x < 0.0f ? -1.0f : 1.0f) : (direction.y < 0.0f ? -1.0f : 1.0f);
        const rendering_engine::ui::rect& start = rects[from];
        const core::math::vec2 centre = (start.min + start.max) * 0.5f;
        std::optional<std::size_t> best;
        float best_score = std::numeric_limits<float>::max();
        for (std::size_t index = 0; index < rects.size(); ++index)
        {
            if (index == from)
            {
                continue;
            }
            const rendering_engine::ui::rect& other = rects[index];
            const core::math::vec2 other_centre = (other.min + other.max) * 0.5f;
            const float along = horizontal ? (other_centre.x - centre.x) * sign : (other_centre.y - centre.y) * sign;
            if (along <= 0.0f)
            {
                continue;
            }
            // The gap between the two along the direction, edge to edge, and across it; none where they overlap.
            const float ahead = horizontal ? (sign > 0.0f ? other.min.x - start.max.x : start.min.x - other.max.x)
                                           : (sign > 0.0f ? other.min.y - start.max.y : start.min.y - other.max.y);
            const float gap = horizontal ? std::max({other.min.y - start.max.y, start.min.y - other.max.y, 0.0f})
                                         : std::max({other.min.x - start.max.x, start.min.x - other.max.x, 0.0f});
            // The centres' distance only breaks ties between rects the same distance away.
            const float score = std::max(ahead, 0.0f) + 4.0f * gap + 0.01f * along;
            if (score < best_score)
            {
                best_score = score;
                best = index;
            }
        }
        return best;
    }
} // namespace runtime
