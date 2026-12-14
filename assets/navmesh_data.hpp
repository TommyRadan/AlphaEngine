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

namespace assets::navmesh
{
    /** @brief The version of the baked-mesh file this build writes and reads. */
    inline constexpr std::uint32_t baked_mesh_version = 1;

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
