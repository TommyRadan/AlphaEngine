// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file render_origin.hpp
 * @brief The origin the renderer draws relative to, kept near the camera.
 *
 * World positions are doubles (@c runtime::node::world_matrix), but the GPU
 * reads floats, which step in about 8 mm 100 km from the origin. The render
 * extraction therefore writes every proxy's pose relative to a render
 * origin (@c core::math::relative_to): the passes, the shaders and every
 * proxy work in **render space**, world space shifted by the origin, where
 * the camera and what it sees are near zero whatever their world position.
 *
 * The origin moves only when the camera strays far from it, to a point of a
 * coarse grid near the camera (@ref next_render_origin), so it stays still
 * for long stretches and a scene near the world's origin renders with the
 * origin at zero, exactly as it would without one. Its height stays 0: a
 * world is large across, not up, and the sky, the clouds and the water read
 * heights in render space as world heights.
 *
 * Device-free so it is unit-testable.
 */

#pragma once

#include <core/export.hpp>
#include <core/math/dvec3.hpp>

namespace rendering_engine
{
    /// The grid the render origin snaps to, in metres.
    inline constexpr double render_origin_grid = 1024.0;

    /**
     * How far, along X or Y, the camera may stray from the render origin
     * before the origin moves to it, in metres: a float steps in about
     * 0.25 mm there.
     */
    inline constexpr double render_origin_reach = 2048.0;

    /**
     * @brief The render origin for a camera at @p eye, given the origin
     *        @p current: @p current while the camera is within
     *        @ref render_origin_reach of it along X and Y, otherwise the
     *        point of the @ref render_origin_grid nearest @p eye, at height
     *        0.
     */
    ALPHA_API core::math::dvec3 next_render_origin(const core::math::dvec3& current,
                                                   const core::math::dvec3& eye) noexcept;
} // namespace rendering_engine
