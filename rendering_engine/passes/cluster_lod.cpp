// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/passes/cluster_lod.hpp>

#include <algorithm>

#include <core/math/vec4.hpp>

namespace rendering_engine
{
    namespace
    {
        // The largest error the kernel treats as finite; a root's parent
        // error (the largest float) projects to it.
        constexpr float unbounded = 3.0e38f;
    } // namespace

    float projected_cluster_error(const cluster_lod_view& view,
                                  const core::math::mat4& world,
                                  float world_scale,
                                  const core::math::vec3& center,
                                  float radius,
                                  float error)
    {
        if (error >= unbounded)
        {
            return unbounded;
        }
        const float world_error = error * world_scale;
        if (view.scale < 0.0f)
        {
            return world_error * -view.scale;
        }
        const core::math::vec4 placed = world * core::math::vec4{center, 1.0f};
        const core::math::vec3 offset{placed.x - view.eye.x, placed.y - view.eye.y, placed.z - view.eye.z};
        const float distance = core::math::length(offset) - radius * world_scale;
        return world_error * view.scale / std::max(distance, 1.0e-4f);
    }

    bool cluster_cut_selected(float own_error, float parent_error, float threshold, const cluster_residency& residency)
    {
        return residency.present && parent_error > threshold && (own_error <= threshold || residency.source_absent);
    }

    bool cluster_level_selected(const cluster_lod_view& view,
                                const core::math::mat4& world,
                                float world_scale,
                                const assets::mesh_cluster& cluster,
                                const cluster_residency& residency)
    {
        if (view.scale == 0.0f)
        {
            return cluster_cut_selected(cluster.lod_error, cluster.parent_error, 0.0f, residency);
        }
        return cluster_cut_selected(
            projected_cluster_error(
                view, world, world_scale, cluster.lod_center, cluster.lod_radius, cluster.lod_error),
            projected_cluster_error(
                view, world, world_scale, cluster.parent_center, cluster.parent_radius, cluster.parent_error),
            view.threshold,
            residency);
    }
} // namespace rendering_engine
