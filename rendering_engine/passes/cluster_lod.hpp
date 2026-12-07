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

    /** @brief Which of a cluster's groups are held (see @c cluster_cut_selected). */
    struct cluster_residency
    {
        // Whether the cluster's own group is resident.
        bool present{true};
        // Whether the finer group the cluster stands for is absent, so that
        // the cluster is drawn in its place.
        bool source_absent{false};
    };

    /**
     * @brief The residency a cluster record's flags give
     *        (@c gpu_cluster::errors.z, resources/mesh_arena.hpp): bit 0
     *        sets its group absent, bit 1 its finer source group absent.
     */
    inline cluster_residency cluster_residency_of_flags(uint32_t flags) noexcept
    {
        return cluster_residency{.present = (flags & 1u) == 0u, .source_absent = (flags & 2u) != 0u};
    }

    /**
     * @brief The cut rule over projected errors: a resident cluster is drawn
     *        when its parent's error covers more than @p threshold and its
     *        own covers at most @p threshold or its finer group is absent.
     *        With every group resident the cut it draws is closed.
     */
    ALPHA_API bool
    cluster_cut_selected(float own_error, float parent_error, float threshold, const cluster_residency& residency = {});

    /**
     * @brief Whether @p view draws @p cluster of a hierarchy: its own error
     *        covers at most the threshold and its parent's more (without a
     *        scale, the finest level: an error of 0 under a coarser parent).
     */
    ALPHA_API bool cluster_level_selected(const cluster_lod_view& view,
                                          const core::math::mat4& world,
                                          float world_scale,
                                          const assets::mesh_cluster& cluster,
                                          const cluster_residency& residency = {});
} // namespace rendering_engine
