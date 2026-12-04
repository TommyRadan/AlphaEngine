// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file ambient_occlusion.hpp
 * @brief The device-free half of the ground-truth ambient occlusion: the
 *        sampling each quality takes, the horizon integral of one slice and
 *        the temporal accumulation's weights, mirrored by
 *        @c shaders/include/gtao.hlsli and the pass's kernels.
 *
 * Ground-truth ambient occlusion (Jimenez et al., "Practical Realtime
 * Strategies for Accurate Indirect Occlusion", 2016) cuts the hemisphere
 * above a pixel into slices, planes through the view vector, each at an
 * angle about it. In each slice it searches the depth buffer both ways from
 * the pixel for the horizon, the highest occluder within the radius, and
 * integrates the cosine-weighted visibility between the two horizons in
 * closed form. Averaged over slice angles spread around the view vector the
 * result is the cosine-weighted fraction of the hemisphere above the
 * pixel's normal that sees past every occluder: 1 for a pixel nothing
 * occludes, whatever its normal, 0 for one closed in.
 */

#pragma once

#include <cstdint>

#include <core/export.hpp>
#include <core/math/vec3.hpp>
#include <rendering_engine/post_settings.hpp>

namespace rendering_engine
{
    /** @brief The directions and steps @ref ambient_occlusion_pass searches per pixel. */
    struct ambient_occlusion_sampling
    {
        /// Slices: directions about the view vector, each searched both ways.
        uint32_t slices{0};

        /// Depth taps per slice and side.
        uint32_t steps{0};

        constexpr bool operator==(const ambient_occlusion_sampling& other) const noexcept = default;
    };

    /**
     * @brief The sampling @p quality takes: low one slice of four steps each
     *        way, medium two of six, high four of eight.
     */
    ALPHA_API ambient_occlusion_sampling ambient_occlusion_sampling_for(ambient_occlusion_quality quality) noexcept;

    /**
     * @brief The cosine-weighted visibility of one slice, mirrored by
     *        @c gtao_slice_visibility in @c shaders/include/gtao.hlsli.
     *
     * @p normal is the pixel's unit normal and @p view the unit vector from
     * the pixel toward the eye, both in view space. @p direction is the
     * slice's direction, a unit vector across the screen in view space that
     * need not be orthogonal to @p view. @p horizon_cos_positive and
     * @p horizon_cos_negative are the highest cosines, against @p view, of
     * the occluders the search found along @p direction and against it (-1
     * for none); a horizon below the plane of the pixel's normal counts as
     * that plane.
     *
     * The result is the slice's share of the visibility: the pass averages
     * it over its slices, and over uniformly spread slice angles it averages
     * to 1 for an unoccluded pixel. A slice whose plane is perpendicular to
     * the normal contributes 0.
     */
    ALPHA_API float gtao_slice_visibility(const core::math::vec3& normal,
                                          const core::math::vec3& view,
                                          const core::math::vec3& direction,
                                          float horizon_cos_positive,
                                          float horizon_cos_negative) noexcept;

    /**
     * @brief The visibility the lit materials darken their ambient light by,
     *        for a computed @p visibility and the settings' @p intensity:
     *        @p visibility clamped to [0, 1], raised to @p intensity.
     *        Mirrored by the upsample kernel.
     */
    ALPHA_API float ambient_occlusion_shade(float visibility, float intensity) noexcept;

    /// The most frames the temporal accumulation averages a pixel over.
    constexpr uint32_t ambient_occlusion_history_frames = 8;

    /**
     * @brief The weight of the current frame's occlusion in the temporal
     *        blend of a pixel whose history holds @p accumulated frames
     *        (0 after a reset or a disocclusion): 1 / (accumulated + 1), at
     *        least 1 / @ref ambient_occlusion_history_frames. Mirrored by the
     *        temporal kernel.
     */
    ALPHA_API float ambient_occlusion_current_weight(uint32_t accumulated) noexcept;

    /**
     * @brief The half-resolution extent the pass computes at for a full
     *        extent of @p full texels: rounded up, so every full-resolution
     *        pixel has the texel of its 2x2 block, and at least one.
     */
    constexpr uint32_t ambient_occlusion_extent(uint32_t full) noexcept
    {
        return full > 1 ? (full + 1) / 2 : 1;
    }
} // namespace rendering_engine
