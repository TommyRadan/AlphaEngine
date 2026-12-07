// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file cluster_pages.hpp
 * @brief A cluster level-of-detail hierarchy cut into pages: the units
 *        virtualized geometry streams in and out, each whole groups of
 *        clusters with the vertices and triangles they draw.
 */

#pragma once

#include <cstdint>
#include <span>

#include <assets/mesh_data.hpp>

namespace assets
{
    /** @brief How @ref build_cluster_pages fills pages. */
    struct cluster_page_options
    {
        /**
         * @brief The payload a page aims to stay within, in bytes; a group
         *        larger than this fills a page of its own.
         */
        uint32_t page_size{64 * 1024};
    };

    /**
     * @brief Cuts @p mesh's cluster hierarchy (@ref mesh_data::cluster_hierarchy)
     *        into pages, @ref mesh_data::cluster_pages.
     *
     * The clusters that share a parent group (the same parent error and
     * sphere) form a group; a coarser cluster's source is the group whose
     * error and sphere it carries as its own. A group's parents are the
     * groups holding the clusters made from it, so the groups form a
     * directed acyclic graph down from the roots (the clusters no group
     * simplified further, one group of their own). The groups are packed into
     * pages coarsest first, whole, in the order of their depth below the
     * roots, so each page depends only on pages before it, and the roots'
     * pages on none. Each page's payload is built in @ref cluster_page::bytes.
     *
     * Geometry without a hierarchy, or already paged, gets no pages. Returns
     * the number of pages.
     */
    uint32_t build_cluster_pages(mesh_data& mesh, const cluster_page_options& options = {});

    /**
     * @brief The geometry words of a page's payload, @p payload being
     *        @ref cluster_page::size bytes laid out as @ref cluster_page
     *        describes; empty when @p payload is too short for @p page.
     */
    std::span<const uint32_t> cluster_page_geometry(const cluster_page& page,
                                                    std::span<const std::byte> payload) noexcept;

    /**
     * @brief The vertex records of a page's payload: @ref cluster_page::vertex_count
     *        records of @p stride bytes after its geometry words; empty when
     *        @p payload is too short.
     */
    std::span<const std::byte>
    cluster_page_vertices(const cluster_page& page, std::span<const std::byte> payload, uint32_t stride) noexcept;
} // namespace assets
