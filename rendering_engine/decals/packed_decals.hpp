// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file packed_decals.hpp
 * @brief The GPU layout of a view's decals, and how they are binned into
 *        the light clusters.
 *
 * The light cluster pass packs a view's selected decals (@ref view_decals)
 * into a storage buffer of @ref gpu_decal records, in blend order, and its
 * kernel lists in each cluster every decal whose box, bounded in view
 * space (@ref decal_view_bounds), meets the cluster's view-space box
 * (@ref light_cluster_bounds). The lit materials then blend, per
 * fragment, the decals of its cluster (@c shaders/include/decals.hlsli).
 * The functions here are the C++ twins of the kernel's and the shader's,
 * so the tests check the binning without a device.
 */

#pragma once

#include <cstdint>
#include <span>
#include <vector>

#include <core/export.hpp>
#include <core/math/aabb.hpp>
#include <core/math/mat4.hpp>
#include <rendering_engine/decals/decal_selection.hpp>
#include <rendering_engine/lighting/light_clusters.hpp>

namespace rendering_engine
{
    /**
     * @brief std430 mirror of the @c Decal record
     *        (shaders/include/decals.hlsli), 176 bytes.
     */
    struct gpu_decal
    {
        // The rows of the world-to-box matrix: a world position p maps to
        // the decal's unit box coordinates (dot(row, (p, 1)) per axis),
        // inside the box when each is within [-0.5, 0.5].
        float world_to_box[3][4]{};

        // The box's half axes in the world (xyz; w unused): the decal's X
        // (its forward, the direction it projects along), Y and Z axes
        // scaled to half its extents.
        float axes[3][4]{};

        // xyz the box's centre in the world, w the opacity: the colour's
        // alpha times the view's distance fade.
        float centre[4]{};

        // rgb the albedo tint, a the albedo strength.
        float color[4]{};

        // x the normal strength, y the surface strength, z the roughness,
        // w the metalness.
        float params[4]{};

        // x the cosine of the angle fade's start, y of its end (see
        // @ref decal_angle_cosines); zw unused.
        float fade[4]{};

        // x the decal atlas layer of its albedo map (its normal and surface
        // maps take the two after it), y the maps it has
        // (@ref decal_map_albedo, ...); zw unused.
        uint32_t info[4]{};
    };
    static_assert(sizeof(gpu_decal) == 176, "gpu_decal mirrors a std430 struct");

    /**
     * @brief The w of the cluster grid's info (@ref gpu_light_cluster_params):
     *        @p count decals in its low 16 bits and the most decals a cluster
     *        lists, @p per_cluster held to @ref max_decals_per_cluster, in its
     *        high 16 bits.
     */
    ALPHA_API uint32_t pack_decal_cluster_info(uint32_t count, uint32_t per_cluster) noexcept;

    /** @brief The record of @p selected (see @ref gpu_decal). */
    ALPHA_API gpu_decal pack_decal(const selected_decal& selected) noexcept;

    /** @brief Replaces @p out with the records of @p decals' decals, in their order. */
    ALPHA_API void pack_decals(const view_decals& decals, std::vector<gpu_decal>& out);

    /**
     * @brief The view-space box enclosing @p decal's box seen through
     *        @p view: its centre in view space, grown by its half axes'
     *        absolute view-space extents.
     */
    ALPHA_API core::math::aabb decal_view_bounds(const core::math::mat4& view, const gpu_decal& decal) noexcept;

    /**
     * @brief Whether the light cluster kernel lists @p decal in @p cluster
     *        of the grid @p params describes: its view-space bounds meet the
     *        cluster's view-space box (@ref light_cluster_bounds).
     */
    ALPHA_API bool
    decal_meets_cluster(const gpu_light_cluster_params& params, uint32_t cluster, const gpu_decal& decal) noexcept;

    /**
     * @brief The decals the light cluster kernel lists in @p cluster: the
     *        indices of @p decals meeting it, ascending, at most
     *        @p capacity.
     */
    ALPHA_API void assign_decal_cluster(const gpu_light_cluster_params& params,
                                        uint32_t cluster,
                                        std::span<const gpu_decal> decals,
                                        uint32_t capacity,
                                        std::vector<uint32_t>& out);
} // namespace rendering_engine
