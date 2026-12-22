// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file view_depth.hpp
 * @brief The depth convention of a view of the scene, and the maths that
 *        reads its depth back; mirrored by
 *        @c shaders/include/depth_utils.hlsli.
 *
 * A camera's projection (@ref camera::get_projection_matrix) puts the near
 * plane at depth @ref view_depth_near and the far plane at
 * @ref view_depth_far: the depth is reversed, near 1 and far 0
 * (core::math::perspective_reversed). A 32-bit float depth buffer stores
 * that value unchanged, and its exponent then compensates the perspective
 * divide, so surfaces a kilometre out are told apart about as well, for
 * their distance, as surfaces beside the camera.
 *
 * Every pass that draws into a view's depth clears it to
 * @ref view_depth_far and tests with @ref view_depth_compare, or with
 * @ref view_depth_compare_equal over a depth already laid down, and every
 * pass that reads it goes through the functions here rather than comparing
 * with a literal.
 *
 * What a pass renders for a light (a shadow map, a hair opacity map) or for
 * a surface cache card is no view of the scene: those passes name their own
 * convention.
 */

#pragma once

#include <algorithm>

#include <core/math/mat4.hpp>
#include <core/math/vec2.hpp>
#include <core/math/vec3.hpp>
#include <core/math/vec4.hpp>
#include <rendering_engine/gpu/types.hpp>

namespace rendering_engine
{
    /**
     * @brief The format of the depth attachment of a view's HDR scene
     *        colour. No pass over it uses a stencil, so it has none.
     *        @c gpu::texture_format::depth24_stencil8 is no substitute: its
     *        fixed-point depth loses the precision reversing gains.
     */
    inline constexpr gpu::texture_format view_scene_depth_format = gpu::texture_format::depth32_float;

    /** @brief The depth of a point on the near plane. */
    inline constexpr float view_depth_near = 1.0f;

    /** @brief The depth of a point on the far plane, which a view's depth is cleared to. */
    inline constexpr float view_depth_far = 0.0f;

    /** @brief Passes a fragment nearer than what the depth holds. */
    inline constexpr gpu::compare_function view_depth_compare = gpu::compare_function::greater;

    /** @brief Passes a fragment nearer than, or at, what the depth holds. */
    inline constexpr gpu::compare_function view_depth_compare_equal = gpu::compare_function::greater_equal;

    /**
     * @brief The smallest clip-space w a depth is unprojected with, one over
     *        the longest view depth it gives: a point the projection puts at
     *        infinity lands that far away instead of dividing by zero.
     */
    inline constexpr float view_depth_min_w = 1.0e-9f;

    /** @brief Whether @p depth is what a view's depth is cleared to: no surface was drawn there. */
    constexpr bool depth_is_background(float depth) noexcept
    {
        return depth <= view_depth_far;
    }

    /** @brief Whether depth @p a is nearer the camera than depth @p b by more than @p margin, in depth. */
    constexpr bool depth_is_nearer(float a, float b, float margin = 0.0f) noexcept
    {
        return a > b + margin;
    }

    /**
     * @brief The positive view depth, along the camera's forward axis, of
     *        @p depth through a perspective projection with its planes at
     *        @p near_plane and @p far_plane, which may be infinite. The
     *        background maps to @p far_plane, or to
     *        1 / @ref view_depth_min_w when that is nearer.
     */
    constexpr float linearize_depth(float depth, float near_plane, float far_plane) noexcept
    {
        const float w = (depth + (1.0f - depth) * (near_plane / far_plane)) / near_plane;
        return 1.0f / std::max(w, view_depth_min_w);
    }

    /**
     * @brief The point that projects to @p ndc at @p depth: in view space
     *        through the inverse of a projection, in the world through the
     *        inverse of a view-projection.
     */
    inline core::math::vec3
    unproject_point(const core::math::mat4& inverse, const core::math::vec2& ndc, float depth) noexcept
    {
        const core::math::vec4 point = inverse * core::math::vec4{ndc.x, ndc.y, depth, 1.0f};
        return core::math::vec3{point.x, point.y, point.z} / std::max(point.w, view_depth_min_w);
    }

    /**
     * @brief The direction, not normalised, from the near plane into the
     *        view of the ray through @p ndc, for a far plane at any distance.
     */
    inline core::math::vec3 unproject_ray(const core::math::mat4& inverse, const core::math::vec2& ndc) noexcept
    {
        const core::math::vec4 near_point = inverse * core::math::vec4{ndc.x, ndc.y, view_depth_near, 1.0f};
        const core::math::vec4 far_point = inverse * core::math::vec4{ndc.x, ndc.y, view_depth_far, 1.0f};
        return core::math::vec3{far_point.x, far_point.y, far_point.z} * near_point.w -
               core::math::vec3{near_point.x, near_point.y, near_point.z} * far_point.w;
    }

    /**
     * @brief The positive view depth of @p depth through
     *        @p inverse_projection, the inverse of a perspective or an
     *        orthographic projection.
     */
    inline float unproject_view_depth(const core::math::mat4& inverse_projection, float depth) noexcept
    {
        return -unproject_point(inverse_projection, core::math::vec2{0.0f, 0.0f}, depth).z;
    }
} // namespace rendering_engine
