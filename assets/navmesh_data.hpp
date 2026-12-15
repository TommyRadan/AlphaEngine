// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file navmesh_data.hpp
 * @brief A baked navigation mesh: the tiles a build made, with what each
 *        was built from, in a file a game ships so its navigation needs no
 *        build at start-up.
 *
 * A baked mesh holds the @ref build_settings and the @ref tiling it was
 * built with and, for every tile, the tile's signature
 * (@ref tile_signatures) and its Detour tile data (@ref build_tile), empty
 * for a tile with no walkable area, or @ref absent_tile_signature and no data
 * for a tile the bake did not hold.
 * The runtime's navigation (runtime/navigation) takes a baked tile in
 * place of building it while the settings and the layout are the same and
 * the tile's signature still matches the scene's geometry; any other tile
 * it builds, so a baked mesh that is out of date costs build time, never a
 * wrong mesh.
 *
 * **The file** (a @c .navmesh asset, which the cook checks and ships as it
 * is): the magic @c ANAV, a little-endian @c u32
 * version (@ref baked_mesh_version), the scene's path (a @c u32 size and
 * its UTF-8 bytes), the settings and the tiling as
 * little-endian @c u32 / @c f32 fields, a @c u32 tile count, then per tile
 * its column and row (@c i32 each), its signature (@c u64) and its data
 * (a @c u32 size, 0 for a tile with no walkable area, then Detour's bytes
 * as Detour wrote them, in the machine's byte order: every platform the
 * engine builds for is little-endian). Reading checks each tile's Detour header (its magic, its
 * version and its coordinates) and that every tile is there once, so a
 * file of another Detour version is refused rather than handed to Detour.
 *
 * **The coarse graph** of a streamed world's mesh (@ref coarse_graph),
 * which plans a path to ground whose cells are not loaded: the world's
 * cells by name, its regions (the sets of cells a tile lies in, one of each
 * grid that holds it; a tile is loaded while its region's cells all are),
 * the portals where the mesh crosses from one region into another, each
 * with the two regions and a point of the mesh on the crossing, and the
 * links between two portals of the same region, each with that region and
 * the length of the path between them over its tiles alone (two portals
 * between the same two regions have a link through each region a path
 * within it joins them through). A file with one is of version 3 and holds
 * it after the tiles: a @c u32 count and each cell's name, a @c u32 count
 * and each region as a @c u32 count of cell indices and the indices, a
 * @c u32 count and each portal as its two region indices (@c u32) and its
 * point (three @c f32, relative to the mesh's origin as the tiles are), a
 * @c u32 count and each link as its two portal indices and its region
 * (@c u32 each) and its cost (@c f32).
 * Version 2, whose links name no region, is read with each link's region
 * the lower one its two portals share. A mesh without one is written as
 * version 1, which has nothing after the tiles.
 *
 * The bytes depend on nothing but the mesh: the same scene baked with the
 * same settings writes the same file, so a check (@c --bake-navmesh-check)
 * can tell a baked file that is out of date by comparing them.
 *
 * Built with the engine's physics (@c ALPHA_WITH_PHYSICS).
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
#include <core/math/vec3.hpp>

namespace assets::navmesh
{
    /**
     * @brief The newest version of the baked-mesh file this build writes and
     *        reads: version 3 for a mesh with a coarse graph, version 1 (also
     *        read) for one without; version 2 is read as well (see the file
     *        notes).
     */
    inline constexpr std::uint32_t baked_mesh_version = 3;

    /** @brief The version of the baked-mesh file whose coarse links name no region. */
    inline constexpr std::uint32_t baked_mesh_version_without_link_regions = 2;

    /** @brief The version of the baked-mesh file without a coarse graph. */
    inline constexpr std::uint32_t baked_mesh_version_without_graph = 1;

    /** @brief A crossing of the mesh from one region of a streamed world into another (see the file notes). */
    struct coarse_portal
    {
        /** @brief The two regions it joins, by index into @ref coarse_graph::regions, the lower first. */
        std::uint32_t from{0};
        std::uint32_t to{0};
        /** @brief A point of the mesh on the crossing, relative to the mesh's origin. */
        core::math::vec3 point{};
    };

    /** @brief A way between two portals of the same region and the length of the path between them. */
    struct coarse_link
    {
        std::uint32_t from{0};
        std::uint32_t to{0};
        /** @brief The region the path between the two portals runs through, one both touch. */
        std::uint32_t region{0};
        float cost{0.0f};
    };

    /** @brief A streamed world's cells, the regions they make and the portals between them (see the file notes). */
    struct coarse_graph
    {
        /** @brief The world's cells by name, in the world's order. */
        std::vector<std::string> cells;
        /** @brief Each region's cells, by index into @ref cells, ascending; empty for ground outside every cell. */
        std::vector<std::vector<std::uint32_t>> regions;
        std::vector<coarse_portal> portals;
        std::vector<coarse_link> links;

        /** @brief Whether it holds nothing: a mesh outside a streamed world. */
        bool empty() const noexcept
        {
            return cells.empty();
        }
    };

    /**
     * @brief The signature a bake gives a tile it does not hold: one of a
     *        streamed world's cells that were not loaded, or one Detour
     *        could not take. A load never takes such a tile in place of
     *        building it.
     */
    inline constexpr std::uint64_t absent_tile_signature = ~std::uint64_t{0};

    /** @brief One tile of a baked mesh. */
    struct baked_tile
    {
        tile_coordinate coordinate{};
        /** @brief The tile's entry of @ref tile_signatures when it was built. */
        std::uint64_t signature{0};
        /** @brief Detour's tile data (@ref build_tile); empty when the tile has no walkable area. */
        std::vector<std::byte> data;
    };

    /** @brief See the file notes. */
    struct baked_mesh
    {
        /** @brief The VFS path of the scene file it was baked from (@c / separators); empty when not known. */
        std::string scene;
        build_settings settings;
        tiling layout;
        /** @brief Every tile of @ref layout, each once. */
        std::vector<baked_tile> tiles;
        /** @brief A streamed world's coarse graph; empty for a mesh outside one. */
        coarse_graph graph;
    };

    /** @brief Whether @p a and @p b build the same tiles from the same geometry. */
    ALPHA_API bool same_settings(const build_settings& a, const build_settings& b) noexcept;

    /** @brief Whether @p a and @p b cut the same bounds into the same tiles. */
    ALPHA_API bool same_tiling(const tiling& a, const tiling& b) noexcept;

    /** @brief The bytes of @p mesh's file (see the file notes). */
    ALPHA_API std::vector<std::byte> write_baked_mesh(const baked_mesh& mesh);

    /**
     * @brief Reads a baked mesh's file; @c std::nullopt with @p error set
     *        when @p bytes are not one this build reads (another version,
     *        cut short, a tile whose Detour header does not match).
     */
    ALPHA_API std::optional<baked_mesh> read_baked_mesh(std::span<const std::byte> bytes, std::string& error);
} // namespace assets::navmesh
