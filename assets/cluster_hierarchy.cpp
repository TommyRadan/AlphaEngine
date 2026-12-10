// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <assets/cluster_hierarchy.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <limits>
#include <vector>

#include <core/math/aabb.hpp>
#include <core/math/vec3.hpp>

#include <meshoptimizer.h>

namespace assets
{
    namespace
    {
        // The limits build_clusters cuts clusters to, which a mesh shader
        // draws a cluster within.
        constexpr std::size_t max_vertices = 64;
        constexpr std::size_t max_triangles = 124;
        constexpr float cone_weight = 0.25f;

        struct sphere
        {
            core::math::vec3 center{};
            float radius{0.0f};
        };

        // One cluster while the hierarchy is built: its triangles, the
        // surface error it stands for and its sphere, and its parent's, set
        // once a group simplifies it.
        struct work_cluster
        {
            std::vector<uint32_t> indices;
            sphere self{};
            float self_error{0.0f};
            sphere parent{};
            float parent_error{std::numeric_limits<float>::max()};
            // The full level's cluster it is, or none for a coarser one.
            std::size_t full_level{std::numeric_limits<std::size_t>::max()};
        };

        const float* positions_of(const mesh_data& mesh)
        {
            return reinterpret_cast<const float*>(mesh.vertex_bytes.data());
        }

        // A sphere enclosing @p spheres.
        sphere enclosing(const std::vector<sphere>& spheres)
        {
            std::vector<float> centers;
            std::vector<float> radii;
            centers.reserve(spheres.size() * 3);
            radii.reserve(spheres.size());
            for (const sphere& s : spheres)
            {
                centers.insert(centers.end(), {s.center.x, s.center.y, s.center.z});
                radii.push_back(s.radius);
            }
            const meshopt_Bounds bounds = meshopt_computeSphereBounds(
                centers.data(), spheres.size(), sizeof(float) * 3, radii.data(), sizeof(float));
            sphere result{core::math::vec3{bounds.center[0], bounds.center[1], bounds.center[2]}, bounds.radius};
            // The generator's sphere is approximate; it is grown until it
            // holds every one it was made from, so spheres nest.
            for (const sphere& s : spheres)
            {
                const float reach = core::math::length(s.center - result.center) + s.radius;
                result.radius = std::max(result.radius, reach);
            }
            return result;
        }

        // @p indices cut into clusters, each with its triangles in the
        // order a mesh shader draws them.
        std::vector<std::vector<uint32_t>> cut(const mesh_data& mesh, const std::vector<uint32_t>& indices)
        {
            const std::size_t vertex_count = mesh.vertex_bytes.size() / mesh.vertex_stride;
            const std::size_t bound = meshopt_buildMeshletsBound(indices.size(), max_vertices, max_triangles);
            std::vector<meshopt_Meshlet> meshlets(bound);
            std::vector<unsigned int> meshlet_vertices(bound * max_vertices);
            std::vector<unsigned char> meshlet_triangles(bound * max_triangles * 3);
            const std::size_t count = meshopt_buildMeshlets(meshlets.data(),
                                                            meshlet_vertices.data(),
                                                            meshlet_triangles.data(),
                                                            indices.data(),
                                                            indices.size(),
                                                            positions_of(mesh),
                                                            vertex_count,
                                                            mesh.vertex_stride,
                                                            max_vertices,
                                                            max_triangles,
                                                            cone_weight);
            std::vector<std::vector<uint32_t>> clusters;
            clusters.reserve(count);
            for (std::size_t m = 0; m < count; ++m)
            {
                const meshopt_Meshlet& meshlet = meshlets[m];
                unsigned int* local_vertices = &meshlet_vertices[meshlet.vertex_offset];
                unsigned char* local_triangles = &meshlet_triangles[meshlet.triangle_offset];
                meshopt_optimizeMeshlet(local_vertices, local_triangles, meshlet.triangle_count, meshlet.vertex_count);
                std::vector<uint32_t>& cluster = clusters.emplace_back();
                cluster.reserve(std::size_t{meshlet.triangle_count} * 3);
                for (uint32_t i = 0; i < meshlet.triangle_count * 3; ++i)
                {
                    cluster.push_back(local_vertices[local_triangles[i]]);
                }
            }
            return clusters;
        }

        // The cluster @p work's triangles, from @p first_index, with its box,
        // sphere, cone and errors.
        mesh_cluster describe(const mesh_data& mesh, const work_cluster& work, uint32_t first_index)
        {
            const std::size_t vertex_count = mesh.vertex_bytes.size() / mesh.vertex_stride;
            const float* positions = positions_of(mesh);
            mesh_cluster cluster;
            cluster.first_index = first_index;
            cluster.index_count = static_cast<uint32_t>(work.indices.size());
            bool first = true;
            for (const uint32_t vertex : work.indices)
            {
                const float* p = positions + std::size_t{vertex} * (mesh.vertex_stride / sizeof(float));
                const core::math::vec3 position{p[0], p[1], p[2]};
                cluster.bounds =
                    first ? core::math::aabb{position, position} : core::math::merge(cluster.bounds, position);
                first = false;
            }
            const meshopt_Bounds bounds = meshopt_computeClusterBounds(
                work.indices.data(), work.indices.size(), positions, vertex_count, mesh.vertex_stride);
            cluster.sphere_center = {bounds.center[0], bounds.center[1], bounds.center[2]};
            cluster.sphere_radius = bounds.radius;
            cluster.cone_apex = {bounds.cone_apex[0], bounds.cone_apex[1], bounds.cone_apex[2]};
            cluster.cone_axis = {bounds.cone_axis[0], bounds.cone_axis[1], bounds.cone_axis[2]};
            cluster.cone_cutoff = bounds.cone_cutoff;
            cluster.lod_center = work.self.center;
            cluster.lod_radius = work.self.radius;
            cluster.lod_error = work.self_error;
            cluster.parent_center = work.parent.center;
            cluster.parent_radius = work.parent.radius;
            cluster.parent_error = work.parent_error;
            return cluster;
        }
    } // namespace

    uint32_t build_cluster_hierarchy(mesh_data& mesh, const cluster_hierarchy_options& options)
    {
        if (mesh.clusters.size() < std::max<uint32_t>(options.min_clusters, 2) || !mesh.cluster_hierarchy.empty() ||
            mesh.vertex_stride < sizeof(float) * 3 || mesh.vertex_stride % sizeof(float) != 0)
        {
            return 0;
        }
        const std::size_t vertex_count = mesh.vertex_bytes.size() / mesh.vertex_stride;
        const float* positions = positions_of(mesh);

        // The full level's clusters, which stand for the surface itself.
        std::vector<work_cluster> all;
        all.reserve(mesh.clusters.size() * 2);
        for (std::size_t c = 0; c < mesh.clusters.size(); ++c)
        {
            const mesh_cluster& cluster = mesh.clusters[c];
            work_cluster& work = all.emplace_back();
            work.indices.assign(mesh.indices.begin() + cluster.first_index,
                                mesh.indices.begin() + cluster.first_index + cluster.index_count);
            work.self = sphere{cluster.sphere_center, cluster.sphere_radius};
            work.full_level = c;
        }

        std::vector<std::size_t> level(all.size());
        for (std::size_t i = 0; i < level.size(); ++i)
        {
            level[i] = i;
        }
        for (uint32_t depth = 1; depth < options.max_levels && level.size() > 1; ++depth)
        {
            // Group the level's clusters by the vertices they share.
            std::vector<uint32_t> cluster_indices;
            std::vector<uint32_t> cluster_counts;
            for (const std::size_t c : level)
            {
                cluster_indices.insert(cluster_indices.end(), all[c].indices.begin(), all[c].indices.end());
                cluster_counts.push_back(static_cast<uint32_t>(all[c].indices.size()));
            }
            std::vector<uint32_t> partition(level.size());
            const std::size_t group_count = meshopt_partitionClusters(partition.data(),
                                                                      cluster_indices.data(),
                                                                      cluster_indices.size(),
                                                                      cluster_counts.data(),
                                                                      level.size(),
                                                                      positions,
                                                                      vertex_count,
                                                                      mesh.vertex_stride,
                                                                      options.group_size);
            std::vector<std::vector<std::size_t>> groups(group_count);
            for (std::size_t i = 0; i < level.size(); ++i)
            {
                groups[partition[i]].push_back(level[i]);
            }

            std::vector<std::size_t> next;
            for (const std::vector<std::size_t>& group : groups)
            {
                if (group.size() < 2)
                {
                    // Nothing to merge with: left a root of this level.
                    continue;
                }
                std::vector<uint32_t> merged;
                std::vector<sphere> spheres;
                float child_error = 0.0f;
                for (const std::size_t c : group)
                {
                    merged.insert(merged.end(), all[c].indices.begin(), all[c].indices.end());
                    spheres.push_back(all[c].self);
                    child_error = std::max(child_error, all[c].self_error);
                }
                const std::size_t triangles = merged.size() / 3;
                const std::size_t target =
                    static_cast<std::size_t>(static_cast<float>(triangles) * options.reduction) * 3;
                std::vector<uint32_t> simplified(merged.size());
                float error = 0.0f;
                // The group's border is locked, so a coarser group still
                // meets its neighbours wherever they are drawn at.
                const std::size_t count = meshopt_simplify(simplified.data(),
                                                           merged.data(),
                                                           merged.size(),
                                                           positions,
                                                           vertex_count,
                                                           mesh.vertex_stride,
                                                           std::max<std::size_t>(target, 3),
                                                           std::numeric_limits<float>::max(),
                                                           meshopt_SimplifyLockBorder | meshopt_SimplifySparse |
                                                               meshopt_SimplifyErrorAbsolute,
                                                           &error);
                if (count == 0 || static_cast<float>(count) > static_cast<float>(merged.size()) * options.min_progress)
                {
                    continue;
                }
                simplified.resize(count);

                const sphere group_sphere = enclosing(spheres);
                // Above every child's error, never equal to it: a group made
                // only of clusters cut from one group can get that group's
                // sphere exactly, and the error is then what tells the two
                // apart (assets/cluster_pages.cpp keys groups by both).
                const float group_error =
                    std::max(error, std::nextafter(child_error, std::numeric_limits<float>::infinity()));
                for (const std::size_t c : group)
                {
                    all[c].parent = group_sphere;
                    all[c].parent_error = group_error;
                }
                for (std::vector<uint32_t>& indices : cut(mesh, simplified))
                {
                    work_cluster coarser;
                    coarser.indices = std::move(indices);
                    coarser.self = group_sphere;
                    coarser.self_error = group_error;
                    next.push_back(all.size());
                    all.push_back(std::move(coarser));
                }
            }
            if (next.empty())
            {
                break;
            }
            level = std::move(next);
        }
        if (all.size() == mesh.clusters.size())
        {
            return 0;
        }

        // The full level's clusters keep their runs; the coarser ones follow
        // every index the geometry has.
        std::vector<mesh_cluster> hierarchy;
        hierarchy.reserve(all.size());
        for (const work_cluster& work : all)
        {
            if (work.full_level != std::numeric_limits<std::size_t>::max())
            {
                mesh_cluster& full = mesh.clusters[work.full_level];
                full.lod_center = work.self.center;
                full.lod_radius = work.self.radius;
                full.lod_error = 0.0f;
                full.parent_center = work.parent.center;
                full.parent_radius = work.parent.radius;
                full.parent_error = work.parent_error;
                hierarchy.push_back(full);
                continue;
            }
            const auto first_index = static_cast<uint32_t>(mesh.indices.size());
            mesh.indices.insert(mesh.indices.end(), work.indices.begin(), work.indices.end());
            hierarchy.push_back(describe(mesh, work, first_index));
        }
        mesh.cluster_hierarchy = std::move(hierarchy);
        return static_cast<uint32_t>(mesh.cluster_hierarchy.size());
    }
} // namespace assets
