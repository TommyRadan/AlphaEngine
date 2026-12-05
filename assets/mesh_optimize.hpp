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
} // namespace assets
