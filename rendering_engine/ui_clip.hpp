// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file ui_clip.hpp
 * @brief The rect a UI element's quads are clipped to, and the scissor
 *        rectangle it becomes on a drawable of a given size.
 */

#pragma once

#include <cstdint>

#include <core/export.hpp>
#include <core/math/vec2.hpp>
#include <rendering_engine/gpu/handle.hpp>

namespace rendering_engine
{
    /**
     * @brief An axis-aligned clip rect in UI space (drawable pixels, (0, 0)
     *        at the top-left corner, +y down), each edge an anchor fraction
     *        of the drawable plus a pixel offset.
     *
     * The same affine form as a @ref ui_vertex position: the rect is
     * resolved against the drawable's live size when the UI pass draws, so
     * a clip anchored to a corner or stretched with the drawable follows a
     * resize without the element being captured again.
     */
    struct ALPHA_API ui_clip
    {
        core::math::vec2 anchor_min{0.0f, 0.0f};
        core::math::vec2 anchor_max{0.0f, 0.0f};
        core::math::vec2 offset_min{0.0f, 0.0f};
        core::math::vec2 offset_max{0.0f, 0.0f};

        /** @brief The clip's top-left corner on a drawable @p size pixels large. */
        core::math::vec2 resolved_min(const core::math::vec2& size) const;

        /** @brief The clip's bottom-right corner on a drawable @p size pixels large. */
        core::math::vec2 resolved_max(const core::math::vec2& size) const;
    };

    ALPHA_API bool operator==(const ui_clip& a, const ui_clip& b);
    ALPHA_API bool operator!=(const ui_clip& a, const ui_clip& b);

    /**
     * @brief What lies behind a panel, blurred, drawn under it: the UI
     *        pass copies the composition target behind @ref rect, blurs it
     *        by a Gaussian of @ref blur pixels' deviation (a CSS
     *        @c backdrop-filter: blur(...)) and draws it into the rounded
     *        rect before the panel's quads (rendering_engine/passes/ui_backdrop.hpp).
     */
    struct ui_backdrop
    {
        ui_clip rect;
        /** @brief The rounded rect's corner radius, in pixels. */
        float radius{0.0f};
        /** @brief The blur's standard deviation, in pixels. */
        float blur{0.0f};

        bool operator==(const ui_backdrop& other) const
        {
            return rect == other.rect && radius == other.radius && blur == other.blur;
        }
    };

    /**
     * @brief A mask a UI element's pixels are cut to beyond its scissor: a
     *        rounded rect of the drawable, in a @ref ui_clip's affine form,
     *        and the alpha of an image stretched over it.
     *
     * The UI pass hands it to the ui shader, which multiplies every
     * fragment by the rounded rect's coverage, smoothed over a pixel, and
     * by the image's alpha there (rendering_engine/ui/mask.hpp has the CPU
     * twin). The rect is upright: an element's rotation turns its quads,
     * not its mask.
     */
    struct ui_mask
    {
        ui_clip rect;
        /** @brief The rounded rect's corner radius, in pixels. */
        float radius{0.0f};
        /** @brief The image whose alpha the mask takes; an invalid handle for none. */
        gpu::texture image{};

        bool operator==(const ui_mask& other) const
        {
            return rect == other.rect && radius == other.radius && image == other.image;
        }
    };

    /**
     * @brief A scissor rectangle in whole pixels, in the terms
     *        @c gpu::render_pass_encoder::set_scissor takes: @ref x and
     *        @ref y are its top-left corner, measured from the target's
     *        top-left corner (see @c gpu::scissor_rect).
     */
    struct ui_scissor
    {
        int32_t x{0};
        int32_t y{0};
        int32_t width{0};
        int32_t height{0};

        /** @brief Whether the scissor covers no pixel, so a draw under it can be skipped. */
        bool empty() const noexcept
        {
            return width <= 0 || height <= 0;
        }
    };

    ALPHA_API bool operator==(const ui_scissor& a, const ui_scissor& b);
    ALPHA_API bool operator!=(const ui_scissor& a, const ui_scissor& b);

    /**
     * @brief The scissor that keeps exactly the pixels whose centres lie in
     *        @p clip on a target @p width x @p height pixels large.
     *
     * A pixel is kept when its centre lies inside the resolved rect, the
     * min edges inclusive and the max edges exclusive (the rasteriser's own
     * rule for a quad covering the same rect), and the result is clamped to
     * the target. A clip that misses the target, or is inverted, has an
     * empty scissor.
     */
    ALPHA_API ui_scissor resolve_scissor(const ui_clip& clip, uint32_t width, uint32_t height);

    /** @brief The scissor covering the whole of a @p width x @p height target. */
    ALPHA_API ui_scissor full_scissor(uint32_t width, uint32_t height);
} // namespace rendering_engine
