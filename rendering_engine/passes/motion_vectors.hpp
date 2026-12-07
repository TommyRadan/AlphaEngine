// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file motion_vectors.hpp
 * @brief The maths of the screen-space motion vectors the velocity pass
 *        writes, mirrored by shaders/passes/velocity.hlsl and
 *        shaders/passes/object_velocity.hlsl.
 *
 * Device-free so it is unit-testable. A motion vector is the UV-space
 * displacement of the surface under a pixel since the previous frame,
 * @c current_uv - @c previous_uv, both on the unjittered pixel grid, so the
 * TAA resolve reads its history at @c uv - motion and motion blur smears
 * along it.
 *
 * Two sources write it. Every pixel first gets the camera's motion,
 * reconstructed from the scene depth (@ref camera_reprojection,
 * @ref reprojected_motion): right for everything that did not move by
 * itself, the background included. A draw that moved since the previous
 * frame (@ref mesh_draw::moved) is then drawn again, its vertices placed by
 * both its current and its previous model matrix (and joint palette), and
 * writes @ref clip_motion where its fragment is the surface the scene depth
 * holds (@ref object_fragment_visible).
 */

#pragma once

#include <core/math/mat4.hpp>
#include <core/math/vec2.hpp>
#include <core/math/vec4.hpp>

namespace rendering_engine
{
    // A fragment of a moved draw writes its motion when its view-space
    // depth is no further than the scene depth's by this fraction of that
    // depth plus @ref object_velocity_depth_bias (in view-space units). The
    // velocity pass draws without a depth buffer of its own and compares in
    // its fragment stage, since its vertex stage is not the material's and
    // need not place a vertex at bit-identical depth; the slack absorbs that
    // difference while still rejecting a surface hidden behind another.
    inline constexpr float object_velocity_depth_tolerance = 0.01f;
    inline constexpr float object_velocity_depth_bias = 0.001f;

    // The NDC position @p ndc as a texture coordinate (top-left origin, y
    // down), as coordinates.hlsli's ndc_to_uv.
    core::math::vec2 ndc_to_uv(const core::math::vec2& ndc);

    // The motion of a point at @p current_clip this frame and
    // @p previous_clip the frame before (both clip-space positions through
    // unjittered view-projections): the difference of their UVs after the
    // perspective divide.
    core::math::vec2 clip_motion(const core::math::vec4& current_clip, const core::math::vec4& previous_clip);

    // The matrix that takes an unjittered NDC point of this frame
    // (@p view_projection) to the previous frame's clip space
    // (@p previous_view_projection): @c previous * inverse(current). A
    // camera that did not move gives the identity.
    core::math::mat4 camera_reprojection(const core::math::mat4& view_projection,
                                         const core::math::mat4& previous_view_projection);

    // The camera motion of the pixel at @p uv whose scene depth is
    // @p depth, rasterised with the NDC offset @p jitter: the jitter is
    // undone from the pixel's NDC position, which @p reprojection
    // (@ref camera_reprojection) takes to the previous frame.
    core::math::vec2 reprojected_motion(const core::math::mat4& reprojection,
                                        const core::math::vec2& uv,
                                        float depth,
                                        const core::math::vec2& jitter);

    // The view-space depth (positive in front of the camera) of the NDC
    // depth @p depth, through @p inverse_projection, the inverse of the
    // camera's projection.
    float view_depth(const core::math::mat4& inverse_projection, float depth);

    // Whether a fragment of a moved draw at view-space depth
    // @p fragment_depth is the surface the scene depth holds at
    // @p scene_depth (see @ref object_velocity_depth_tolerance).
    bool object_fragment_visible(float fragment_depth, float scene_depth);

    // Whether a fragment of a moved point draw at view-space depth
    // @p fragment_depth is the point the scene depth holds at
    // @p scene_depth: as @ref object_fragment_visible, and not in front of
    // it by more than the same slack, since the velocity pass draws a point
    // wider than its material does and its overhang lies in front of the
    // pixels around it.
    bool object_point_fragment_visible(float fragment_depth, float scene_depth);
} // namespace rendering_engine
