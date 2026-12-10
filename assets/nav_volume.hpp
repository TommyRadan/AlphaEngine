// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file nav_volume.hpp
 * @brief Flying navigation: a sparse voxel octree of the free space inside a
 *        box, built from triangles, the paths through it and its baked file.
 *        The CPU half, with no scene or runtime dependency
 *        (runtime/navigation builds one per @c nav_volume component).
 *
 * **The octree.** The box is covered by a cube whose side is the voxel size
 * times a power of two, centred on the box. A cube no triangle comes within
 * the agent's radius of is a free leaf, however large; one a triangle does
 * is cut into eight, down to cubes of the voxel size, which are blocked.
 * Space far from geometry is a few large leaves and space near it many
 * small ones, so the octree holds far fewer cells than a grid of the voxel
 * size. Only surfaces block: the inside of a closed shape is free but
 * walled in by blocked cells, so no path from outside reaches it.
 *
 * **Paths** (@ref find_path) are found with A* over the free leaves, from
 * the leaf a point is in to the leaf of the other, each leaf joined to the
 * free leaves it shares a face with and every step costing the distance
 * between the leaves' centres; the cells' centres are then pulled straight
 * wherever the line between two of them stays in free space
 * (@ref segment_clear), so a path goes straight over and around what blocks
 * it rather than from cell to cell.
 *
 * **The file** (a @c .navvolume asset, which the cook checks and ships as it
 * is): the magic @c ANVV, a little-endian @c u32 version
 * (@ref baked_volume_version), the scene's path (a @c u32 size and its UTF-8
 * bytes), the signature of the geometry it was built from (@c u64), the
 * settings, the box and the cube (@c f32 fields), the depth (@c u32) and the
 * node count (@c u32), then per node its first child (@c u32, 0 for a leaf)
 * and its state (@c u8). The same geometry and settings write the same
 * bytes.
 *
 * Coordinates are the engine's (+Z up), relative to wherever the caller
 * puts the origin (the runtime builds a volume about a point of a 1024 m
 * grid near it). Built with the engine's physics (@c ALPHA_WITH_PHYSICS).
 * Thread-safe: a build or query touches only what it is handed.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include <assets/navmesh_build.hpp>
#include <core/export.hpp>
#include <core/math/aabb.hpp>
#include <core/math/vec3.hpp>

namespace assets::nav_volume
{
    /** @brief The version of the baked-volume file this build writes and reads. */
    inline constexpr std::uint32_t baked_volume_version = 1;

    /** @brief The deepest an octree is cut: a cube of 1024 voxels a side. */
    inline constexpr std::uint32_t max_depth = 10;

    /** @brief How a volume is built. Lengths in metres. */
    struct build_settings
    {
        /** @brief The side of the smallest cell, near geometry. */
        float voxel_size{0.5f};
        /** @brief How far from every surface the agent keeps its centre. */
        float agent_radius{0.5f};

        bool operator==(const build_settings&) const = default;
    };

    /** @brief Whether a cell is free to fly through. */
    enum class cell_state : std::uint8_t
    {
        free = 0,
        blocked = 1,
    };

    /** @brief One node of the octree: a leaf, or the parent of eight nodes. */
    struct node
    {
        /** @brief The index of the first of its eight children, which follow one another; 0 for a leaf. */
        std::uint32_t first_child{0};
        /** @brief A leaf's state; a parent's is @c blocked. */
        cell_state state{cell_state::free};

        bool operator==(const node&) const = default;
    };

    /** @brief A cell: a node and the cube it covers. */
    struct cell
    {
        std::uint32_t index{0};
        core::math::vec3 min{};
        float size{0.0f};

        core::math::vec3 center() const noexcept
        {
            return min + core::math::vec3{size * 0.5f, size * 0.5f, size * 0.5f};
        }
    };

    /** @brief A built volume (see the file notes). */
    struct ALPHA_API volume
    {
        /** @brief The VFS path of the scene file it was built from (@c / separators); empty when not known. */
        std::string scene;
        /** @brief The signature of the geometry it was built from (@ref geometry_signature). */
        std::uint64_t signature{0};
        build_settings settings;
        /** @brief The box it was asked to cover. */
        core::math::aabb bounds{};
        /** @brief The cube the root covers: its lowest corner and its side. */
        core::math::vec3 origin{};
        float size{0.0f};
        /** @brief How many times the root is cut to reach a voxel. */
        std::uint32_t depth{0};
        /** @brief The nodes, the root first. */
        std::vector<node> nodes;

        /** @brief Whether it holds no node. */
        bool empty() const noexcept
        {
            return nodes.empty();
        }

        /** @brief The leaf @p point is in, or @c std::nullopt outside the cube. */
        std::optional<cell> leaf_at(const core::math::vec3& point) const;

        /** @brief Whether @p point is in a free leaf. */
        bool is_free(const core::math::vec3& point) const;

        /** @brief How many leaves are free and how many blocked. */
        std::size_t free_leaves() const;
        std::size_t blocked_leaves() const;
    };

    /**
     * @brief The signature of what @ref build reads: @p settings, @p bounds
     *        and the triangles of @p geometry that come within the agent's
     *        radius of @p bounds, whatever order they are in.
     */
    ALPHA_API std::uint64_t geometry_signature(const navmesh::input_geometry& geometry,
                                               const core::math::aabb& bounds,
                                               const build_settings& settings);

    /** @brief The volume of the free space inside @p bounds around @p geometry's triangles. */
    ALPHA_API volume build(const navmesh::input_geometry& geometry,
                           const core::math::aabb& bounds,
                           const build_settings& settings);

    /**
     * @brief Whether the segment from @p from to @p to stays in free cells,
     *        tested at steps of half a voxel and at its ends.
     */
    ALPHA_API bool segment_clear(const volume& space, const core::math::vec3& from, const core::math::vec3& to);

    /**
     * @brief The points of a path from @p from to @p to through the free
     *        space of @p space (the first @p from, the last @p to), pulled
     *        straight; empty when either is outside it or in a blocked cell,
     *        or no path joins them. @p max_expansions bounds the search.
     */
    ALPHA_API std::vector<core::math::vec3> find_path(const volume& space,
                                                      const core::math::vec3& from,
                                                      const core::math::vec3& to,
                                                      std::size_t max_expansions = 65536);

    /** @brief The bytes of @p space's file (see the file notes). */
    ALPHA_API std::vector<std::byte> write_volume(const volume& space);

    /**
     * @brief Reads a baked volume's file; @c std::nullopt with @p error set when @p bytes are not one this build
     *        reads (another version, cut short, a child index out of range).
     */
    ALPHA_API std::optional<volume> read_volume(std::span<const std::byte> bytes, std::string& error);
} // namespace assets::nav_volume
