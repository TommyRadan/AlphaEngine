// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file mask.hpp
 * @brief The masks a widget cuts its subtree to beyond the rectangle
 *        scissor: its rounded shape, or an image's alpha stretched over it,
 *        for drawing and hit testing alike.
 *
 * Device-free; the CPU twin of the mask in @c shaders/materials/ui.hlsl.
 * An element carries an @ref element_mask (@ref element::set_mask), which
 * it hands its proxy as a @ref ui_mask, and its hit test
 * (@ref element::clip_contains) takes a point only where the mask covers at
 * least half of it (@ref mask_contains), reading the image's alpha from the
 * copy the mask keeps on the CPU.
 */

#pragma once

#include <cstdint>
#include <memory>
#include <vector>

#include <core/export.hpp>
#include <core/math/vec2.hpp>
#include <rendering_engine/gpu/handle.hpp>
#include <rendering_engine/ui/layout_rect.hpp>
#include <rendering_engine/ui_clip.hpp>

namespace rendering_engine::ui
{
    /** @brief An image's alpha, rows top first, kept on the CPU for hit tests through a mask. */
    struct mask_alpha
    {
        std::uint32_t width{0};
        std::uint32_t height{0};
        std::vector<std::uint8_t> alpha;

        /** @brief The alpha, 0 to 1, of the texel under @p uv (0 to 1 across the image), 0 outside it. */
        ALPHA_API float at(core::math::vec2 uv) const;
    };

    /**
     * @brief A mask an element is cut to: @ref rect placed in the drawable as
     *        a top-level element (its rotation ignored) with corners of
     *        @ref radius pixels, and, where it has one, the alpha of
     *        @ref image stretched over it, @ref alpha its copy for hit tests.
     */
    struct element_mask
    {
        layout_rect rect;
        float radius{0.0f};
        gpu::texture image{};
        std::shared_ptr<const mask_alpha> alpha;

        bool operator==(const element_mask& other) const
        {
            return rect == other.rect && radius == other.radius && image == other.image && alpha == other.alpha;
        }
    };

    /** @brief What the UI pass draws @p mask as. */
    ALPHA_API ui_mask to_ui_mask(const element_mask& mask);

    /**
     * @brief How much of the pixel centred on @p point a rounded rect from
     *        @p min to @p max with corners of @p radius covers, smoothed over
     *        one pixel, as the ui shader finds it.
     */
    ALPHA_API float
    rounded_mask_coverage(core::math::vec2 point, core::math::vec2 min, core::math::vec2 max, float radius);

    /**
     * @brief Whether @p mask, placed in @p drawable, covers at least half of
     *        the pixel at @p point: inside its rounded rect, and, with an
     *        image, where the image's alpha is at least a half.
     */
    ALPHA_API bool mask_contains(const element_mask& mask, const rect& drawable, core::math::vec2 point);
} // namespace rendering_engine::ui
