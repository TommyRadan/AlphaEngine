// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file widget_transform.hpp
 * @brief The widget transform of a UI document's styles (@c translate,
 *        @c scale, @c rotate) applied to the rects its layout placed.
 *
 * Device-free. The layout places every widget as if it had no transform;
 * then each widget's transform, a translation in points and a scale and a
 * turn about its pivot, is composed with its parent's, so a widget carries
 * its children with it, and the result places its rect in the drawable. A
 * widget with no transform on it or above it keeps the rect the layout
 * gave it, exactly.
 */

#pragma once

#include <vector>

#include <core/export.hpp>
#include <core/math/vec2.hpp>
#include <rendering_engine/ui/document.hpp>

namespace rendering_engine::ui
{
    /** @brief An affine map of the drawable's pixels: x' = a x + c y + tx, y' = b x + d y + ty. */
    struct affine_2d
    {
        float a{1.0f};
        float b{0.0f};
        float c{0.0f};
        float d{1.0f};
        float tx{0.0f};
        float ty{0.0f};

        /** @brief This map after @p first: a point goes through @p first, then through this. */
        affine_2d operator*(const affine_2d& first) const;

        core::math::vec2 apply(const core::math::vec2& point) const
        {
            return core::math::vec2{a * point.x + c * point.y + tx, b * point.x + d * point.y + ty};
        }

        bool is_identity() const
        {
            return a == 1.0f && b == 0.0f && c == 0.0f && d == 1.0f && tx == 0.0f && ty == 0.0f;
        }
    };

    /**
     * @brief @p style's own transform about @p pivot (pixels of the
     *        drawable), its translation in points drawn @p scale pixels each.
     */
    ALPHA_API affine_2d widget_transform(const computed_style& style, const core::math::vec2& pivot, float scale);

    /**
     * @brief @p rect, placed in a drawable @p drawable pixels large, moved by
     *        @p transform: its pivot carried to where the map takes it, its
     *        size scaled by the map's scale along each axis and its rotation
     *        turned by the map's, pinned to the drawable's top-left corner.
     */
    ALPHA_API layout_rect transform_rect(const layout_rect& rect,
                                         const affine_2d& transform,
                                         const core::math::vec2& drawable);

    /**
     * @brief Applies every placed widget's transform (its style's), composed
     *        with its parents', to its rect and its clip, in a drawable
     *        @p drawable pixels large at @p scale pixels per point; the
     *        accumulated map of each widget goes in @p transforms when given,
     *        by index.
     */
    ALPHA_API void apply_widget_transforms(std::vector<placed_widget>& placed,
                                           const core::math::vec2& drawable,
                                           float scale,
                                           std::vector<affine_2d>* transforms = nullptr);
} // namespace rendering_engine::ui
