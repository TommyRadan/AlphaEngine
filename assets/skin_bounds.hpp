// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file skin_bounds.hpp
 * @brief Conservative bounds of skinned geometry: a bind-pose box per joint,
 *        and the box those boxes enclose under a joint palette.
 */

#pragma once

#include <optional>
#include <span>
#include <vector>

#include <core/math/aabb.hpp>
#include <core/math/mat4.hpp>

namespace assets
{
    struct mesh_data;

    /**
     * @brief The bind-pose box of the vertices each joint moves.
     *
     * Entry @c j encloses the position of every vertex of @p data that names
     * palette entry @c j with a weight above zero, or is empty when no vertex
     * does. The result is empty unless @p data holds
     * @c vertex_format::position_uv_normal_tangent_skin records.
     */
    std::vector<std::optional<core::math::aabb>> compute_joint_bounds(const mesh_data& data);

    /**
     * @brief A box that holds the skinned geometry whose per-joint boxes are
     *        @p joint_bounds when it is drawn with the joint palette
     *        @p palette, in the space the palette maps into.
     *
     * Linear blend skinning moves a vertex to @c sum(w_i * M_i * p) with
     * non-negative weights that sum to one: a convex combination of the
     * points @c M_i * p. Each of those lies in joint @c i's box transformed
     * by @c M_i, since @c p lies in that joint's bind-pose box, so the box
     * around every transformed joint box holds the vertex whatever the pose.
     * It may be larger than the posed mesh but never clips it. A joint index
     * past the end of @p palette is read as the last entry, as the skinning
     * vertex stage clamps it.
     *
     * @return The box, or @c std::nullopt when @p palette is empty or no
     *         joint moves a vertex.
     */
    std::optional<core::math::aabb>
    compute_skinned_bounds(std::span<const std::optional<core::math::aabb>> joint_bounds,
                           std::span<const core::math::mat4> palette);
} // namespace assets
