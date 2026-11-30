// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/ui_clip.hpp>

#include <algorithm>
#include <cmath>

namespace rendering_engine
{
    namespace
    {
        // The first pixel whose centre lies at or past @p edge: pixel i
        // has its centre at i + 0.5. Clamped to [0, limit].
        int32_t first_pixel_at_or_past(float edge, int32_t limit)
        {
            const float pixel = std::ceil(edge - 0.5f);
            if (!(pixel > 0.0f))
            {
                return 0;
            }
            if (pixel >= static_cast<float>(limit))
            {
                return limit;
            }
            return static_cast<int32_t>(pixel);
        }
    } // namespace

    core::math::vec2 ui_clip::resolved_min(const core::math::vec2& size) const
    {
        return anchor_min * size + offset_min;
    }

    core::math::vec2 ui_clip::resolved_max(const core::math::vec2& size) const
    {
        return anchor_max * size + offset_max;
    }

    bool operator==(const ui_clip& a, const ui_clip& b)
    {
        return a.anchor_min == b.anchor_min && a.anchor_max == b.anchor_max && a.offset_min == b.offset_min &&
               a.offset_max == b.offset_max;
    }

    bool operator!=(const ui_clip& a, const ui_clip& b)
    {
        return !(a == b);
    }

    bool operator==(const ui_scissor& a, const ui_scissor& b)
    {
        return a.x == b.x && a.y == b.y && a.width == b.width && a.height == b.height;
    }

    bool operator!=(const ui_scissor& a, const ui_scissor& b)
    {
        return !(a == b);
    }

    ui_scissor resolve_scissor(const ui_clip& clip, uint32_t width, uint32_t height)
    {
        const auto target_width = static_cast<int32_t>(std::min<uint32_t>(width, INT32_MAX));
        const auto target_height = static_cast<int32_t>(std::min<uint32_t>(height, INT32_MAX));
        const core::math::vec2 size{static_cast<float>(width), static_cast<float>(height)};
        const core::math::vec2 min = clip.resolved_min(size);
        const core::math::vec2 max = clip.resolved_max(size);

        // Pixel columns [left, right) and rows [top, bottom), counted from
        // the top-left corner the way UI space is.
        const int32_t left = first_pixel_at_or_past(min.x, target_width);
        const int32_t right = first_pixel_at_or_past(max.x, target_width);
        const int32_t top = first_pixel_at_or_past(min.y, target_height);
        const int32_t bottom = first_pixel_at_or_past(max.y, target_height);
        if (right <= left || bottom <= top)
        {
            return ui_scissor{};
        }

        ui_scissor scissor{};
        scissor.x = left;
        // The scissor's origin is the bottom-left corner.
        scissor.y = target_height - bottom;
        scissor.width = right - left;
        scissor.height = bottom - top;
        return scissor;
    }

    ui_scissor full_scissor(uint32_t width, uint32_t height)
    {
        ui_scissor scissor{};
        scissor.width = static_cast<int32_t>(std::min<uint32_t>(width, INT32_MAX));
        scissor.height = static_cast<int32_t>(std::min<uint32_t>(height, INT32_MAX));
        return scissor;
    }
} // namespace rendering_engine
