// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file layout_rect.hpp
 * @brief Anchored / stretched UI rects in pixel space and hit-testing them.
 *
 * UI space is the drawable in pixels: (0, 0) at the top-left corner, +x
 * right, +y down — the space the ui pass's projection maps and the
 * @ref sprite_batch draws in. Mouse events report window coordinates
 * (logical points), so a cursor goes through @ref window_to_pixels before
 * it is tested against a rect.
 */

#pragma once

#include <core/export.hpp>
#include <core/math/vec2.hpp>
#include <rendering_engine/ui_clip.hpp>

namespace rendering_engine::ui
{
    /** @brief An axis-aligned rect in UI pixels. */
    struct ALPHA_API rect
    {
        core::math::vec2 min{0.0f, 0.0f};
        core::math::vec2 max{0.0f, 0.0f};

        core::math::vec2 size() const;

        /**
         * @brief Whether @p point lies inside: the min edges are inclusive
         *        and the max edges exclusive, so two rects sharing an edge
         *        never both claim a point.
         */
        bool contains(const core::math::vec2& point) const;
    };

    /** @brief Named anchor and pivot points, as fractions of a rect. */
    namespace anchor
    {
        inline constexpr core::math::vec2 top_left{0.0f, 0.0f};
        inline constexpr core::math::vec2 top{0.5f, 0.0f};
        inline constexpr core::math::vec2 top_right{1.0f, 0.0f};
        inline constexpr core::math::vec2 left{0.0f, 0.5f};
        inline constexpr core::math::vec2 center{0.5f, 0.5f};
        inline constexpr core::math::vec2 right{1.0f, 0.5f};
        inline constexpr core::math::vec2 bottom_left{0.0f, 1.0f};
        inline constexpr core::math::vec2 bottom{0.5f, 1.0f};
        inline constexpr core::math::vec2 bottom_right{1.0f, 1.0f};
    } // namespace anchor

    /**
     * @brief Where a UI element sits in its parent rect: anchors, a pivot,
     *        an offset and a size, after Unity's @c RectTransform.
     *
     * The anchors are fractions of the parent. Equal anchors on an axis pin
     * the element to that point and @ref size is its pixel extent there;
     * differing anchors stretch it with the parent between them and
     * @ref size is added to that span (negative to inset). The @ref pivot
     * is the point of the element, a fraction of its own size, that lands
     * @ref position pixels from the anchors' reference point (the anchors
     * lerped by the pivot) and that @ref rotation turns about.
     *
     * Every resolved coordinate is affine in the parent's size, which is
     * what lets @ref sprite_batch hand the anchors to the vertex shader
     * instead of baking pixels: a top-level element follows the drawable
     * through a resize without being rebuilt.
     */
    struct ALPHA_API layout_rect
    {
        core::math::vec2 anchor_min{0.0f, 0.0f};
        core::math::vec2 anchor_max{0.0f, 0.0f};
        core::math::vec2 pivot{0.0f, 0.0f};
        core::math::vec2 position{0.0f, 0.0f};
        core::math::vec2 size{0.0f, 0.0f};

        /** @brief Radians about the pivot; positive turns clockwise on screen. */
        float rotation{0.0f};

        /**
         * @brief An element pinned to @p anchor in its parent, @p size
         *        pixels large, whose @p pivot sits @p position pixels from
         *        the anchor.
         */
        static layout_rect anchored(const core::math::vec2& anchor,
                                    const core::math::vec2& pivot,
                                    const core::math::vec2& position,
                                    const core::math::vec2& size);

        /**
         * @brief An element filling its parent between @p anchor_min and
         *        @p anchor_max, its edges moved in by @p inset_min pixels
         *        at the min side and @p inset_max at the max side. The
         *        pivot is the centre.
         *
         * Meant for anchors that differ on both axes: an axis whose two
         * anchors are equal has no span for the insets to eat into. For
         * an element that stretches along one axis only, fill the fields
         * in directly.
         */
        static layout_rect stretched(const core::math::vec2& anchor_min,
                                     const core::math::vec2& anchor_max,
                                     const core::math::vec2& inset_min = core::math::vec2{0.0f, 0.0f},
                                     const core::math::vec2& inset_max = core::math::vec2{0.0f, 0.0f});

        /** @brief The element's pixel size inside @p parent. */
        core::math::vec2 resolved_size(const rect& parent) const;

        /** @brief Where the pivot lands inside @p parent, in pixels. */
        core::math::vec2 resolved_pivot(const rect& parent) const;

        /** @brief The element's rect inside @p parent, before @ref rotation. */
        rect resolve(const rect& parent) const;

        /**
         * @brief The rect as a clip of a top-level element (one whose parent
         *        is the drawable): what @ref resolve gives against the
         *        drawable, kept affine in its size. @ref rotation is ignored,
         *        since a clip is an axis-aligned scissor.
         */
        ui_clip as_clip() const;

        /**
         * @brief Hit test: whether @p point (pixels, in @p parent's space)
         *        lies on the element, @ref rotation included. Edges follow
         *        @ref rect::contains.
         */
        bool contains(const rect& parent, const core::math::vec2& point) const;
    };

    ALPHA_API bool operator==(const layout_rect& a, const layout_rect& b);
    ALPHA_API bool operator!=(const layout_rect& a, const layout_rect& b);

    /**
     * @brief Converts @p point from window coordinates (logical points,
     *        the space of the mouse events' @c m_x / @c m_y) of a window
     *        @p window_size points large to UI pixels on a drawable
     *        @p pixel_size pixels large. A degenerate window maps nothing
     *        and returns @p point unchanged.
     */
    ALPHA_API core::math::vec2 window_to_pixels(const core::math::vec2& point,
                                                const core::math::vec2& window_size,
                                                const core::math::vec2& pixel_size);

    /**
     * @brief A drawable @p pixel_size pixels large as a UI rect, (0, 0) to
     *        @p pixel_size: the parent of every top-level element.
     */
    ALPHA_API rect drawable_rect(const core::math::vec2& pixel_size);
} // namespace rendering_engine::ui
