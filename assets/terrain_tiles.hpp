// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file terrain_tiles.hpp
 * @brief A terrain cut into one tile per cell of a world's grid, so each tile
 *        streams with its cell (runtime/world_streaming.hpp).
 *
 * A terrain is tiled when it lies on its grid: its side is a whole number n
 * of the grid's cells, its -X, -Y corner on a cell's corner (the grid cut
 * into squares of its cell size from the origin), its heightmap's cells
 * (resolution - 1) a multiple of n and its splat map's texels, along each
 * side, too. Each tile is then a terrain of its own, a cell's side across,
 * centred on its cell:
 *
 * - its heightmap the (resolution - 1) / n + 1 samples across of the whole
 *   one's that lie on its square, so neighbouring tiles share the samples
 *   along their common edge and meet with no step, with the samples one
 *   step beyond each edge as its apron (@ref heightmap::apron): its
 *   neighbour's, so the normals along the edge match, or, along the whole
 *   terrain's border, the border's own, which its normals do not reach
 *   (they reach past only the edges it shares, as the whole terrain's stop
 *   at its border);
 * - its splat map the texels of the whole one's over its square, with no
 *   apron: each tile's texture is sampled within its own texels, so the
 *   layers' blend along a shared edge is each tile's edge texels', the half
 *   texel either side of the edge blending toward its own side alone;
 * - the edges it shares with another tile (@ref terrain_tile_cut::joined_edges),
 *   which hang a skirt that hides the crack against a neighbour drawn at
 *   another level of detail;
 * - where its square lies in the whole terrain's texture space, so its
 *   layers tile across it as across the whole terrain.
 */

#pragma once

#include <cstdint>
#include <optional>
#include <string>

#include <assets/image.hpp>
#include <assets/terrain.hpp>
#include <core/export.hpp>
#include <core/math/dvec3.hpp>
#include <core/math/vec2.hpp>

namespace assets
{
    /** @brief How a terrain lies on a grid: the tiles along each side and the cell of its -X, -Y tile. */
    struct terrain_tiling
    {
        /** @brief The tiles along each side, n. */
        uint32_t tiles{0};
        /** @brief The grid's cell, column and row from the origin, of the terrain's -X, -Y tile. */
        int64_t first_column{0};
        int64_t first_row{0};
        /** @brief The grid's cell size, in metres. */
        double cell_size{0.0};
    };

    /**
     * @brief How the terrain @p heights, @p size metres across and centred on
     *        @p centre (only its X and Y count), with the splat map @p splat
     *        (null for none), lies on a grid of cells @p cell_size metres
     *        across.
     *
     * @return the tiling, or nothing, with @p error saying why, when the
     *         terrain is not on the grid (see the file comment), its maps do
     *         not divide into its tiles, or it has no valid heightmap.
     */
    ALPHA_API std::optional<terrain_tiling> plan_terrain_tiles(const heightmap& heights,
                                                               const image* splat,
                                                               double size,
                                                               const core::math::dvec3& centre,
                                                               double cell_size,
                                                               std::string& error);

    /** @brief One tile of a terrain (see the file comment). */
    struct terrain_tile_cut
    {
        /** @brief The tile's column and row within the terrain, from its -X, -Y corner. */
        uint32_t column{0};
        uint32_t row{0};
        /** @brief The grid's cell it lies on, column and row from the origin. */
        int64_t cell_column{0};
        int64_t cell_row{0};
        /** @brief Its samples, with its apron. */
        heightmap heights;
        /** @brief Its splat map's texels; empty for a terrain without one. */
        image splat;
        /** @brief Its centre in the world (X and Y; Z the whole terrain's). */
        core::math::dvec3 centre{};
        /** @brief The edges it shares with another tile, of @ref terrain_edge. */
        uint8_t joined_edges{0};
        /** @brief Where its texture space starts in the whole terrain's, and its share of it. */
        core::math::vec2 uv_offset{};
        float uv_scale{1.0f};
    };

    /**
     * @brief The tile at @p column, @p row of @p tiling, cut from @p heights
     *        and @p splat (null for none), the terrain @p tiling was planned
     *        for, centred on @p centre.
     */
    ALPHA_API terrain_tile_cut cut_terrain_tile(const heightmap& heights,
                                                const image* splat,
                                                const terrain_tiling& tiling,
                                                const core::math::dvec3& centre,
                                                uint32_t column,
                                                uint32_t row);
} // namespace assets
