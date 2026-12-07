// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file cluster_lod.hpp
 * @brief Which level of a cluster level-of-detail hierarchy a view draws: the
 *        CPU twins of the GPU culling's selection
 *        (shaders/passes/gpu_cull_clusters.hlsl). Device-free.
 */

#pragma once

#include <assets/mesh_data.hpp>
#include <core/export.hpp>
#include <core/math/mat4.hpp>
#include <core/math/vec3.hpp>

namespace rendering_engine
{
    /** @brief The view a cluster's level is picked for (see @c cull_eye). */
    struct cluster_lod_view
    {
        // The eye, for a perspective view.
        core::math::vec3 eye{};
        // Pixels a world length covers per unit of distance from the eye,
        // or, negated, at any distance (an orthographic view); 0 draws the
        // finest level.
        float scale{0.0f};
        // The most pixels an error may cover.
        float threshold{1.0f};
    };

    /**
     * @brief The pixels @p error, measured in the object-space sphere at
     *        @p center of @p radius, covers on screen at most for @p view:
     *        the sphere placed by @p world, the error and radius scaled by
     *        @p world_scale, seen from the sphere's nearest point.
     */
    ALPHA_API float projected_cluster_error(const cluster_lod_view& view,
                                            const core::math::mat4& world,
                                            float world_scale,
                                            const core::math::vec3& center,
                                            float radius,
                                            float error);

    /**
     * @brief Whether @p view draws @p cluster of a hierarchy: its own error
     *        covers at most the threshold and its parent's more (without a
     *        scale, the finest level: an error of 0 under a coarser parent).
     */
    ALPHA_API bool cluster_level_selected(const cluster_lod_view& view,
                                          const core::math::mat4& world,
                                          float world_scale,
                                          const assets::mesh_cluster& cluster);
} // namespace rendering_engine
