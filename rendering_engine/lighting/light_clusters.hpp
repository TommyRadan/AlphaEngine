// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file light_clusters.hpp
 * @brief The cluster grid a view's frustum is divided into for clustered
 *        forward lighting, and the data the cluster pass hands the GPU.
 *
 * The frustum is cut into @ref light_cluster_tiles_x by
 * @ref light_cluster_tiles_y screen tiles, evenly in NDC, and
 * @ref light_cluster_slices depth slices, spaced exponentially in view
 * depth between the near plane and the far plane, or
 * @ref light_cluster_slice_reach when that is nearer (linearly to the far
 * plane when the near plane is at or behind the eye). Each frame the @ref light_cluster_pass assigns
 * every local light whose bounding sphere (@ref local_light_bounds)
 * meets a cluster's view-space box to that cluster, and the lit materials
 * shade a fragment with its cluster's lights only.
 *
 * The cluster of a point is found from its view-space position through
 * the camera's unjittered projection, by the same functions on the CPU
 * (here, for the tests and the editor) and in
 * @c shaders/include/light_clusters.hlsli, so the clusters and the
 * fragments that look them up never disagree, whatever the temporal-AA
 * jitter or the coordinate convention.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include <core/math/aabb.hpp>
#include <core/math/mat4.hpp>
#include <core/math/vec3.hpp>
#include <core/math/vec4.hpp>
#include <rendering_engine/lighting/light_selection.hpp>

namespace rendering_engine
{
    /** @brief Screen tiles across the view. */
    inline constexpr uint32_t light_cluster_tiles_x = 16;

    /** @brief Screen tiles down the view. */
    inline constexpr uint32_t light_cluster_tiles_y = 9;

    /** @brief Depth slices between the near and far planes. */
    inline constexpr uint32_t light_cluster_slices = 24;

    /**
     * @brief The view depth the exponential slices end at when the far plane
     *        lies beyond it, or at infinity: the last slice then holds
     *        everything past its start, and the others stay fine enough where
     *        the lights are.
     */
    inline constexpr float light_cluster_slice_reach = 10000.0f;

    /** @brief Clusters in one view's grid. */
    inline constexpr uint32_t light_cluster_count =
        light_cluster_tiles_x * light_cluster_tiles_y * light_cluster_slices;

    /**
     * @brief The most lights one cluster lists; a cluster that more lights
     *        reach keeps the first this many in packed order.
     */
    inline constexpr uint32_t max_lights_per_cluster = 256;

    /**
     * @brief Where @p cluster's reflection probes start in a view's light-cluster index list: past every
     *        cluster's @p lights_per_cluster lights and @p decals_per_cluster decals, a block of
     *        @p probes_per_cluster + 1 words per cluster, its probe count first, then the probes' indices in blend
     *        order. The CPU twin of @c light_cluster_probe_block in @c shaders/include/light_clusters.hlsli.
     */
    inline constexpr uint32_t light_cluster_probe_block(uint32_t cluster,
                                                        uint32_t lights_per_cluster,
                                                        uint32_t decals_per_cluster,
                                                        uint32_t probes_per_cluster) noexcept
    {
        return light_cluster_count * (lights_per_cluster + decals_per_cluster) + cluster * (probes_per_cluster + 1u);
    }

    /**
     * @brief The words of a view's light-cluster index list: every cluster's lights, then every cluster's decals,
     *        then every cluster's probe block (@ref light_cluster_probe_block).
     */
    inline constexpr std::size_t light_cluster_index_words(uint32_t lights_per_cluster,
                                                           uint32_t decals_per_cluster,
                                                           uint32_t probes_per_cluster) noexcept
    {
        return std::size_t{
            light_cluster_probe_block(light_cluster_count, lights_per_cluster, decals_per_cluster, probes_per_cluster)};
    }

    /** @brief How view depth maps onto the depth slices. */
    struct light_cluster_depth
    {
        // The view depths (distance along the view direction) of the near
        // and far planes.
        float near_depth{0.1f};
        float far_depth{1000.0f};

        // slice = floor(f(depth) * scale + bias), clamped to the slices,
        // where f is the natural logarithm, or the identity when
        // @ref linear.
        float scale{1.0f};
        float bias{0.0f};
        bool linear{false};
    };

    /**
     * @brief The depth slicing of a view through @p projection: its near and
     *        far planes (view_depth.hpp), sliced exponentially as far as
     *        @ref light_cluster_slice_reach, or linearly to the far plane when
     *        the near plane is not in front of the eye.
     */
    light_cluster_depth make_light_cluster_depth(const core::math::mat4& projection) noexcept;

    /** @brief The depth slice holding view depth @p depth, clamped to the slices. */
    uint32_t light_cluster_slice(const light_cluster_depth& depth, float view_depth) noexcept;

    /** @brief The view depth where slice @p slice begins (@p slice = the slice count: where the last one ends). */
    float light_cluster_slice_depth(const light_cluster_depth& depth, uint32_t slice) noexcept;

    /**
     * @brief The cluster holding the view-space point @p view_position:
     *        its screen tile from the point projected through
     *        @p projection (clamped to the grid), its slice from its depth.
     */
    uint32_t light_cluster_index(const core::math::mat4& projection,
                                 const light_cluster_depth& depth,
                                 const core::math::vec3& view_position) noexcept;

    /**
     * @brief std140 mirror of the @c LightClusterParams block
     *        (shaders/include/light_clusters.hlsli), 240 bytes.
     */
    struct gpu_light_cluster_params
    {
        // World to view (the camera's view), view to clip (unjittered)
        // and back.
        core::math::mat4 view{};
        core::math::mat4 projection{};
        core::math::mat4 inverse_projection{};

        // x tiles across, y tiles down, z slices, w lights per cluster.
        uint32_t grid[4]{light_cluster_tiles_x, light_cluster_tiles_y, light_cluster_slices, max_lights_per_cluster};

        // x near depth, y far depth, z slice scale, w slice bias.
        float depth[4]{};

        // x local light count, y 1 for linear depth slices, z reflection
        // probe count, w the decal count (low 16 bits) and the most decals a
        // cluster lists (high 16 bits).
        uint32_t info[4]{};
    };
    static_assert(sizeof(gpu_light_cluster_params) == 240, "gpu_light_cluster_params mirrors a std140 block");

    /**
     * @brief The cluster parameters of a view seen through @p view and the
     *        unjittered @p projection, shading @p local_light_count local
     *        lights with at most @p lights_per_cluster per cluster.
     */
    gpu_light_cluster_params make_light_cluster_params(const core::math::mat4& view,
                                                       const core::math::mat4& projection,
                                                       uint32_t local_light_count,
                                                       uint32_t lights_per_cluster) noexcept;

    /**
     * @brief The view-space box the light cluster kernel
     *        (@c shaders/passes/light_clusters.hlsl) tests lights and decals
     *        against for @p cluster of the grid @p params describes: the
     *        box around the cluster's tile and slice, the edge tiles grown
     *        one tile past the view, the first and last slices past the near
     *        and far planes, and every box by an epsilon relative to its
     *        depth. The C++ twin of the kernel's.
     */
    core::math::aabb light_cluster_bounds(const gpu_light_cluster_params& params, uint32_t cluster) noexcept;

    /**
     * @brief The bounding spheres of @p lights' local lights in the order
     *        they are packed (the points, then the spots, then the area lights): xyz the world
     *        centre, w the radius, or -1 for an unbounded light, which
     *        every cluster lists.
     */
    void pack_light_cluster_bounds(const view_lights& lights, std::vector<core::math::vec4>& out);
} // namespace rendering_engine
