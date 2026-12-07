// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file mesh_optimize.hpp
 * @brief The cook step's mesh optimisation and level-of-detail generation,
 *        through meshoptimizer.
 */

#pragma once

#include <cstdint>

#include <assets/mesh_data.hpp>

namespace assets
{
    /** @brief How @ref generate_lods simplifies. */
    struct lod_options
    {
        /** @brief The most levels, the full mesh included. */
        uint32_t max_levels{5};
        /** @brief Each level aims for this fraction of the previous level's triangles. */
        float reduction{0.5f};
        /**
         * @brief The most error a level may have, as a fraction of the mesh's
         *        extent; simplification stops at the first level that would
         *        exceed it.
         */
        float max_error{0.05f};
        /** @brief A level that keeps more than this fraction of the previous one's triangles ends the chain. */
        float min_progress{0.85f};
    };

    /** @brief How @ref build_clusters cuts a mesh. */
    struct cluster_options
    {
        /** @brief The most vertices one cluster uses. */
        uint32_t max_vertices{64};
        /** @brief The most triangles in one cluster (a multiple of 4, as mesh shaders prefer). */
        uint32_t max_triangles{124};
        /**
         * @brief How much meshoptimizer favours clusters whose triangles face
         *        one way (tighter cones) over compact ones, from 0 to 1.
         */
        float cone_weight{0.25f};
        /** @brief Geometry with fewer triangles in its full level gets no clusters. */
        uint32_t min_triangles{512};
    };

    /**
     * @brief Reorders @p mesh for the GPU without changing what it draws: its
     *        triangles for the post-transform vertex cache and then against
     *        overdraw, and its vertices into the order the triangles first
     *        use them, so vertex fetches run forward through memory. The
     *        morph targets' offsets (@ref mesh_data::morph_targets) and the
     *        lightmap UVs (@ref mesh_data::lightmap_uvs) move with the
     *        vertices they belong to.
     *
     * Indexed triangle geometry whose records lead with a @c vec3 position
     * (every named @ref vertex_format) only; anything else, and geometry
     * that already has levels of detail, is left as it is. Returns whether
     * it changed the mesh.
     */
    bool optimize_mesh(mesh_data& mesh);

    /**
     * @brief Appends coarser levels of detail of @p mesh to its indices and
     *        fills @ref mesh_data::lods: the full mesh first, then each level
     *        simplified (meshoptimizer's edge collapse, which keeps the mesh's
     *        borders) to @ref lod_options::reduction of the one before and
     *        reordered for the vertex cache, until a level would exceed
     *        @ref lod_options::max_error, would barely shrink, or
     *        @ref lod_options::max_levels is reached. Every level shares the
     *        vertices. Geometry with morph targets
     *        (@ref mesh_data::morph_targets) gets none: simplification
     *        measures its error on the rest positions alone, and a coarser
     *        level could not follow a target that moves the vertices it
     *        collapsed. Geometry with no coarser level that qualifies keeps no
     *        levels. Returns the number of levels, the full mesh included
     *        (1 when it added none).
     */
    uint32_t generate_lods(mesh_data& mesh, const lod_options& options = {});

    /**
     * @brief Cuts @p mesh's full level into clusters (meshoptimizer's
     *        meshlets) and fills @ref mesh_data::clusters: the full level's
     *        triangles are reordered so each cluster is a run of its indices,
     *        which still draws exactly the same triangles; every coarser level
     *        stays as it is. Each cluster gets its box, its bounding sphere and
     *        its backface cone (see @ref mesh_cluster).
     *
     * Rigid geometry only: geometry with morph targets or skinned records
     * (@c vertex_format::position_uv_normal_tangent_skin) gets none, since
     * bounds taken at rest would not hold its moved vertices; so does
     * geometry @ref optimize_mesh cannot read, geometry that already has
     * clusters and geometry whose full level has fewer than
     * @ref cluster_options::min_triangles triangles. Returns the number of
     * clusters, 0 when it built none.
     */
    uint32_t build_clusters(mesh_data& mesh, const cluster_options& options = {});
} // namespace assets
