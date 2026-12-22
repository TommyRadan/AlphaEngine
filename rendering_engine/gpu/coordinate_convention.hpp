// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file coordinate_convention.hpp
 * @brief The one coordinate convention every render target follows, and
 *        the maths that maps between its spaces.
 *
 * Every backend renders every target (the swapchain, an off-screen
 * colour or depth target, a cascade layer, a cube face, a mip of a
 * chain) through the same convention, the one Direct3D 12 and Metal use
 * natively:
 *
 * - **Clip space and NDC are y-up.** NDC (-1, -1) is the bottom-left
 *   corner of the picture and (1, 1) the top-right, whatever the target.
 *   The Vulkan backend gets there with a negative-height viewport on
 *   every target (@ref y_up_viewport): Vulkan's framebuffer y points
 *   down, and the negative height maps NDC +y to the target's first row.
 * - **Depth is [0, 1].** The projections of @c core::math put clip-space
 *   z in [0, w], the viewport's depth range is [0, 1], so the stored
 *   window depth is NDC z unchanged. Which end is near is the pass's
 *   choice, which its clear value and compare function follow: near 1 and
 *   far 0 in every view of the scene (view_depth.hpp), near 0 and far 1 in
 *   the maps rendered for lights and for surface cache cards.
 * - **The window and the texture origin are the top-left corner.** Row 0
 *   of every target holds the top of its picture, a viewport or scissor
 *   rectangle is measured from the target's top-left corner in pixels
 *   (@c render_pass_encoder::set_viewport, @c set_scissor), a fragment's
 *   window position (@c gl_FragCoord) counts rows from the top, and a
 *   texture coordinate (0, 0) is the top-left corner of the first texel
 *   row, so sampling a target at a coordinate reads the picture at that
 *   place, and a read back image (@c device::read_texture) comes top row
 *   first.
 * - **Front faces are counter-clockwise in NDC.** A pipeline's
 *   @c rasterizer_state::front names the winding as seen in the y-up
 *   picture; the backend keeps that meaning on every target.
 *
 * So NDC and texture coordinates differ only by the direction of y:
 * @ref ndc_to_texture and @ref texture_to_ndc map between them, and
 * `shaders/include/coordinates.hlsli` holds the same functions for the
 * shaders (a fullscreen pass's coordinate, a shadow-map lookup, a
 * reprojection).
 *
 * **Cube maps** are the one place a target is sampled by another rule:
 * a cube lookup picks the face and its texel by the direction, with the
 * face's first row towards the face's -t axis (+y for the side faces),
 * as Vulkan, Direct3D and Metal all specify. A face rendered through
 * @c look_at with the conventional ups (-y for the side faces) puts the
 * opposite edge at the top of the y-up picture, so a cube-face pass
 * renders through @ref cube_face_projection, which mirrors clip-space y,
 * and with the winding @ref cube_face_winding reverses, since the mirror
 * turns every triangle's winding around.
 */

#pragma once

#include <cstdint>

#include <core/math/mat4.hpp>
#include <core/math/vec2.hpp>
#include <rendering_engine/gpu/types.hpp>

namespace rendering_engine::gpu
{
    /**
     * @brief A backend viewport: the window position NDC (-1, -1) maps to
     *        and the signed extent from there to NDC (1, 1), in pixels.
     *
     * NDC x = -1 maps to @c x and x = 1 to @c x + @c width; NDC y = -1
     * maps to @c y and y = 1 to @c y + @c height, so a y-up viewport has a
     * negative @c height and a @c y at its rectangle's bottom edge.
     */
    struct viewport_transform
    {
        float x{0.0f};
        float y{0.0f};
        float width{0.0f};
        float height{0.0f};
    };

    /**
     * @brief A rectangle in window coordinates: pixels from the target's
     *        top-left corner, with a non-negative extent.
     */
    struct window_rect
    {
        int32_t x{0};
        int32_t y{0};
        uint32_t width{0};
        uint32_t height{0};
    };

    /**
     * @brief The viewport that maps NDC onto the window rectangle at
     *        (@p x, @p y) of @p width x @p height, y-up.
     *
     * NDC (-1, 1), the picture's top-left corner, lands on the
     * rectangle's top-left corner (@p x, @p y), and NDC (-1, -1) on its
     * bottom-left corner (@p x, @p y + @p height).
     */
    constexpr viewport_transform y_up_viewport(int32_t x, int32_t y, int32_t width, int32_t height) noexcept
    {
        return viewport_transform{static_cast<float>(x),
                                  static_cast<float>(y) + static_cast<float>(height),
                                  static_cast<float>(width),
                                  -static_cast<float>(height)};
    }

    /**
     * @brief The scissor rectangle for the window rectangle at (@p x, @p y)
     *        of @p width x @p height: the same rectangle, a negative extent
     *        clamped to zero (which discards every fragment).
     */
    constexpr window_rect scissor_rect(int32_t x, int32_t y, int32_t width, int32_t height) noexcept
    {
        return window_rect{
            x, y, width > 0 ? static_cast<uint32_t>(width) : 0u, height > 0 ? static_cast<uint32_t>(height) : 0u};
    }

    /**
     * @brief The texture coordinate of the point at @p ndc of a target's
     *        picture: x from [-1, 1] to [0, 1], y from up to down.
     */
    constexpr core::math::vec2 ndc_to_texture(const core::math::vec2& ndc) noexcept
    {
        return core::math::vec2{ndc.x * 0.5f + 0.5f, 0.5f - ndc.y * 0.5f};
    }

    /** @brief The inverse of @ref ndc_to_texture. */
    constexpr core::math::vec2 texture_to_ndc(const core::math::vec2& uv) noexcept
    {
        return core::math::vec2{uv.x * 2.0f - 1.0f, 1.0f - uv.y * 2.0f};
    }

    /**
     * @brief @p projection with clip-space y mirrored, for rendering a
     *        face of a cube map: the face's first row then holds what the
     *        cube lookup expects there (see the file comment).
     */
    core::math::mat4 cube_face_projection(const core::math::mat4& projection) noexcept;

    /**
     * @brief The front-face winding a cube-face pass names for meshes
     *        whose front faces wind @p winding: the reverse, because
     *        @ref cube_face_projection mirrors the picture.
     */
    constexpr front_face cube_face_winding(front_face winding) noexcept
    {
        return winding == front_face::counter_clockwise ? front_face::clockwise : front_face::counter_clockwise;
    }
} // namespace rendering_engine::gpu
