// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file cluster_hierarchy.hpp
 * @brief The cook step's cluster level-of-detail hierarchy, through
 *        meshoptimizer: coarser clusters simplified from groups of finer
 *        ones, the hierarchy virtualized geometry draws a cut of.
 */

#pragma once

#include <cstdint>

#include <assets/mesh_data.hpp>

namespace assets
{
    /** @brief How @ref build_cluster_hierarchy builds the levels. */
    struct cluster_hierarchy_options
    {
        /** @brief The clusters meshoptimizer's partitioner aims to put in one group. */
        uint32_t group_size{4};
        /** @brief A group is simplified to this fraction of its triangles. */
        float reduction{0.5f};
        /**
         * @brief A group that keeps more than this fraction of its triangles
         *        is not simplified further: its clusters are roots.
         */
        float min_progress{0.85f};
        /** @brief Geometry with fewer clusters in its full level gets no hierarchy. */
        uint32_t min_clusters{16};
        /** @brief The most levels, the full level's included. */
        uint32_t max_levels{24};
    };

    /**
     * @brief Builds @p mesh's cluster level-of-detail hierarchy
     *        (@ref mesh_data::cluster_hierarchy) from the clusters of its full
     *        level (@ref mesh_data::clusters, which @ref build_clusters made).
     *
     * Each level partitions the clusters of the level before into groups of
     * clusters that share vertices (meshoptimizer's partitioner),
     * simplifies each group to @ref cluster_hierarchy_options::reduction of
     * its triangles with the group's border locked, so neighbouring groups
     * still meet, and cuts the result into new clusters of the same limits
     * as @ref build_clusters, until one group is left or no group shrinks.
     * Simplification only removes vertices from use, so every level draws
     * from the mesh's vertices; the new clusters' indices are appended to
     * @ref mesh_data::indices.
     *
     * A group's error is the larger of its simplification's (in object-space
     * units) and its clusters' own, and its sphere encloses theirs, so
     * errors grow and spheres nest up the hierarchy: the clusters it was made
     * from take it as their parent's, and the clusters made from it as their
     * own. The full level's clusters have no error of their own; a cluster no
     * group simplified further is a root, with the largest float as its
     * parent's error. @ref mesh_data::clusters takes the same parents.
     *
     * Geometry without clusters, with fewer than
     * @ref cluster_hierarchy_options::min_clusters of them, or that already
     * has a hierarchy, gets none. Returns the number of clusters in the
     * hierarchy, 0 when it built none.
     */
    uint32_t build_cluster_hierarchy(mesh_data& mesh, const cluster_hierarchy_options& options = {});
} // namespace assets
