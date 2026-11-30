// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/ui/layout_rect.hpp>

#include <cmath>

namespace rendering_engine::ui
{
    core::math::vec2 rect::size() const
    {
        return max - min;
    }

    bool rect::contains(const core::math::vec2& point) const
    {
        return point.x >= min.x && point.x < max.x && point.y >= min.y && point.y < max.y;
    }

    layout_rect layout_rect::anchored(const core::math::vec2& anchor,
                                      const core::math::vec2& pivot,
                                      const core::math::vec2& position,
                                      const core::math::vec2& size)
    {
        layout_rect result{};
        result.anchor_min = anchor;
        result.anchor_max = anchor;
        result.pivot = pivot;
        result.position = position;
        result.size = size;
        return result;
    }

    layout_rect layout_rect::stretched(const core::math::vec2& anchor_min,
                                       const core::math::vec2& anchor_max,
                                       const core::math::vec2& inset_min,
                                       const core::math::vec2& inset_max)
    {
        layout_rect result{};
        result.anchor_min = anchor_min;
        result.anchor_max = anchor_max;
        result.pivot = anchor::center;
        // The span shrinks by both insets, and the centred pivot moves by
        // half their difference to keep each edge where it was asked for.
        result.size = -(inset_min + inset_max);
        result.position = (inset_min - inset_max) * 0.5f;
        return result;
    }

    core::math::vec2 layout_rect::resolved_size(const rect& parent) const
    {
        return (anchor_max - anchor_min) * parent.size() + size;
    }

    core::math::vec2 layout_rect::resolved_pivot(const rect& parent) const
    {
        const core::math::vec2 reference = anchor_min + (anchor_max - anchor_min) * pivot;
        return parent.min + reference * parent.size() + position;
    }

    rect layout_rect::resolve(const rect& parent) const
    {
        const core::math::vec2 extent = resolved_size(parent);
        rect result{};
        result.min = resolved_pivot(parent) - pivot * extent;
        result.max = result.min + extent;
        return result;
    }

    ui_clip layout_rect::as_clip() const
    {
        // resolve()'s corners, expanded: min = anchor_min * S + position -
        // pivot * size, and max = min + (anchor_max - anchor_min) * S + size.
        ui_clip clip{};
        clip.anchor_min = anchor_min;
        clip.anchor_max = anchor_max;
        clip.offset_min = position - pivot * size;
        clip.offset_max = position + (core::math::vec2{1.0f, 1.0f} - pivot) * size;
        return clip;
    }

    bool layout_rect::contains(const rect& parent, const core::math::vec2& point) const
    {
        // Undo the rotation about the pivot, then test the upright rect
        // in pivot-relative pixels.
        const core::math::vec2 relative = point - resolved_pivot(parent);
        const float c = std::cos(rotation);
        const float s = std::sin(rotation);
        const core::math::vec2 upright{c * relative.x + s * relative.y, -s * relative.x + c * relative.y};

        const core::math::vec2 extent = resolved_size(parent);
        rect local{};
        local.min = -(pivot * extent);
        local.max = local.min + extent;
        return local.contains(upright);
    }

    bool operator==(const layout_rect& a, const layout_rect& b)
    {
        return a.anchor_min == b.anchor_min && a.anchor_max == b.anchor_max && a.pivot == b.pivot &&
               a.position == b.position && a.size == b.size && a.rotation == b.rotation;
    }

    bool operator!=(const layout_rect& a, const layout_rect& b)
    {
        return !(a == b);
    }

    core::math::vec2 window_to_pixels(const core::math::vec2& point,
                                      const core::math::vec2& window_size,
                                      const core::math::vec2& pixel_size)
    {
        if (window_size.x <= 0.0f || window_size.y <= 0.0f)
        {
            return point;
        }
        return point * (pixel_size / window_size);
    }

    rect drawable_rect(const core::math::vec2& pixel_size)
    {
        rect result{};
        result.max = pixel_size;
        return result;
    }
} // namespace rendering_engine::ui
