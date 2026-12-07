// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file depth_of_field.hpp
 * @brief The device-free half of the depth of field: the circle of
 *        confusion a camera's lens gives each depth, the bokeh kernel the
 *        blur is gathered through and the parameter block the pass's kernels
 *        read, mirrored by @c shaders/include/depth_of_field.hlsli.
 *
 * A thin lens of focal length f, stopped down to the f-number N and focused
 * at the distance S, images a point at the distance z as a disc on the
 * sensor, its circle of confusion, of diameter
 *
 *     c = (f / N) * f / (S - f) * |z - S| / z.
 *
 * The camera's projection frames the image: a sensor of height
 * h = 2 f tan(fov / 2) behind the lens shows its vertical field of view, so
 * on an image H pixels high the disc's radius is
 *
 *     r(z) = c / h * H / 2 = f H / (4 N (S - f) tan(fov / 2)) * (1 - S / z),
 *
 * signed here: negative in front of the focus (the near field), positive
 * behind it (the far field), and at most the same scale times 1 at infinity.
 * The pass works with that radius in half-resolution pixels, held to
 * @c depth_of_field_settings::max_radius of the image's height.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

#include <core/export.hpp>
#include <core/math/mat4.hpp>
#include <rendering_engine/camera/lens_settings.hpp>
#include <rendering_engine/post_settings.hpp>

namespace rendering_engine
{
    /** @brief The rings of taps around the centre @p quality gathers: low two, medium three, high four. */
    ALPHA_API uint32_t depth_of_field_rings_for(depth_of_field_quality quality) noexcept;

    /** @brief The taps of a kernel of @p rings rings: the centre and 8 k taps on ring k, 1 + 4 rings (rings + 1). */
    constexpr uint32_t depth_of_field_tap_count(uint32_t rings) noexcept
    {
        return 1 + (4 * rings * (rings + 1));
    }

    /// The most rings a kernel has (the high quality's).
    inline constexpr uint32_t depth_of_field_max_rings = 4;

    /// The most taps a kernel has, the length of the parameter block's table.
    inline constexpr uint32_t depth_of_field_max_taps = depth_of_field_tap_count(depth_of_field_max_rings);

    /// Half-resolution pixels along each side of a tile of the near field's
    /// reach (the tile pass's footprint).
    inline constexpr uint32_t depth_of_field_tile_size = 4;

    /// The most tiles the near field's reach is dilated by each way.
    inline constexpr uint32_t depth_of_field_max_tile_reach = 32;

    /** @brief One tap of a bokeh kernel. */
    struct bokeh_tap
    {
        /// Where the tap samples, in units of the blur's radius, from the
        /// pixel the blur is gathered for, in image space (x right, y down).
        float x{0.0f};
        float y{0.0f};

        /// The tap's distance in the aperture's own measure: the fraction
        /// of the blur's radius the aperture's shape spans in its direction,
        /// in [0, 1]. A tap at the radius r * @ref radius of a pixel lies
        /// inside the blur of a point r pixels wide exactly when this holds.
        float radius{0.0f};

        constexpr bool operator==(const bokeh_tap& other) const noexcept = default;
    };

    /**
     * @brief The distance from the centre to the edge of a regular polygon of
     *        @p blade_count sides and circumradius 1 in the direction
     *        @p angle (radians, counter-clockwise from +x as the image shows
     *        it), whose first corner is at @p rotation; 1 for a disc (fewer
     *        than three blades).
     */
    ALPHA_API float bokeh_edge_distance(float angle, int32_t blade_count, float rotation) noexcept;

    /**
     * @brief The kernel of @p rings rings in the aperture's shape:
     *        @ref depth_of_field_tap_count taps, the centre first, then ring
     *        k of @p rings at the radius k / @p rings in the aperture's
     *        measure with 8 k taps spread evenly by angle (every other ring
     *        turned by half a step, so the rings' taps do not line up),
     *        placed on the polygon of @p blade_count blades turned by
     *        @p rotation (@ref bokeh_edge_distance).
     *
     * A tap points from the pixel being gathered toward the point whose blur
     * may reach it, so the kernel is the aperture's shape mirrored through
     * its centre: the blur of a point is the aperture's shape itself.
     */
    ALPHA_API std::vector<bokeh_tap> bokeh_kernel(uint32_t rings, int32_t blade_count, float rotation);

    /** @brief The signed circle of confusion of a lens, as a function of depth. */
    struct circle_of_confusion
    {
        /// The radius, in pixels, of the blur of a point at infinity.
        float scale{0.0f};

        /// The distance in focus, in world units.
        float focus_distance{1.0f};

        /**
         * @brief The signed radius, in pixels, of the blur of a point at the
         *        view depth @p depth (a positive distance along the camera's
         *        forward axis): negative in front of the focus, positive
         *        behind it, 0 on it.
         */
        constexpr float radius(float depth) const noexcept
        {
            return scale * (1.0f - (focus_distance / depth));
        }
    };

    /**
     * @brief Whether @p projection is a perspective projection, the only one
     *        a lens's depth of field is drawn for: its bottom row is the
     *        engine's perspective divide (0, 0, -1, 0).
     */
    ALPHA_API bool depth_of_field_perspective(const core::math::mat4& projection) noexcept;

    /**
     * @brief The circle of confusion of @p lens on an image @p image_height
     *        pixels high, through the perspective @p projection whose
     *        vertical field of view frames it (see the file's comment). The
     *        focus distance is kept beyond the focal length, where the lens
     *        can focus.
     */
    ALPHA_API circle_of_confusion depth_of_field_circle(const lens_settings& lens,
                                                        const core::math::mat4& projection,
                                                        uint32_t image_height) noexcept;

    /**
     * @brief The view depth, a positive distance along the camera's forward
     *        axis, of the window depth @p depth through the perspective
     *        @p projection (the engine's [0, 1] depth: the near plane at 0,
     *        the far plane at 1). Mirrored by @c dof_view_depth.
     */
    ALPHA_API float depth_of_field_view_depth(const core::math::mat4& projection, float depth) noexcept;

    /**
     * @brief Whether a view draws depth of field: the renderer's
     *        @p settings allow it, its camera's @p lens asks for it and the
     *        camera's @p projection is a perspective one.
     */
    ALPHA_API bool depth_of_field_active(const depth_of_field_settings& settings,
                                         const lens_settings& lens,
                                         const core::math::mat4& projection) noexcept;

    /**
     * @brief How many tiles of @ref depth_of_field_tile_size half-resolution
     *        pixels the near field's reach is dilated by each way for blurs
     *        up to @p max_radius half-resolution pixels: enough to carry the
     *        widest blur into every pixel it covers, at most
     *        @ref depth_of_field_max_tile_reach.
     */
    ALPHA_API uint32_t depth_of_field_tile_reach(float max_radius) noexcept;

    /// Floats in the std140 parameter block every stage of the pass reads:
    /// two vec4s, then the kernel's table of @ref depth_of_field_max_taps
    /// vec4s.
    inline constexpr std::size_t depth_of_field_params_floats = 4 * (2 + depth_of_field_max_taps);

    /** @brief What one frame of a view's depth of field is drawn with. */
    struct depth_of_field_frame
    {
        /// The lens's circle of confusion, in half-resolution pixels.
        circle_of_confusion circle{};

        /// The largest blur radius, in half-resolution pixels.
        float max_radius{0.0f};

        /// The kernel's taps (at most @ref depth_of_field_max_taps).
        std::vector<bokeh_tap> kernel;

        /// The perspective's depth terms, for @c dof_view_depth: the view
        /// depth of the window depth d is @ref depth_scale / (d + @ref depth_offset).
        float depth_offset{0.0f};
        float depth_scale{0.0f};

        /// Tiles of the near field's reach dilated each way.
        uint32_t tile_reach{0};
    };

    /**
     * @brief What a view draws its depth of field with: the circle of
     *        confusion of @p lens through @p projection on an image
     *        @p image_height pixels high (the view's output), in
     *        half-resolution pixels, held to the settings' largest radius,
     *        and the kernel of the settings' quality in the lens's aperture
     *        shape.
     */
    ALPHA_API depth_of_field_frame plan_depth_of_field(const depth_of_field_settings& settings,
                                                       const lens_settings& lens,
                                                       const core::math::mat4& projection,
                                                       uint32_t image_height);

    /**
     * @brief The std140 parameter block of @p frame (see
     *        @c shaders/include/depth_of_field.hlsli): vec4 coc {scale, focus
     *        distance, largest radius, tap count}, vec4 depth {offset, scale,
     *        tile reach, 0}, then a vec4 {x, y, radius, 0} per tap, the
     *        unused ones zero.
     */
    ALPHA_API std::array<float, depth_of_field_params_floats>
    pack_depth_of_field_params(const depth_of_field_frame& frame);
} // namespace rendering_engine
