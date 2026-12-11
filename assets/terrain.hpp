// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file terrain.hpp
 * @brief A terrain's CPU data: its heightmap, read from a 16-bit PNG or a
 *        raw R16 file, the heightfield it makes once placed, and the tile
 *        meshes the renderer draws it through.
 *
 * **Layout.** A terrain is square and centred on its node: it spans
 * @c size metres along the node's X and Y axes, from @c -size/2 to
 * @c +size/2, and rises along its +Z (the engine's up) from 0 to
 * @c height_scale metres, a heightmap sample of 65535 standing for the
 * top. Its maps (the heightmap, and the splat map its material blends its
 * layers by) are images seen from above with north up: their first row
 * lies along the terrain's +Y edge and their first column along its -X
 * edge, so a map's texel (u, v) in [0, 1] is the terrain's point
 * (-size/2 + u * size, size/2 - v * size), the texture coordinate every
 * tile vertex carries.
 *
 * **Holes.** A splat map texel whose four weights are all 0 is a hole
 * (@ref is_terrain_hole): the material cuts the surface out there, so the
 * terrain needs no map of its own for them.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <assets/color.hpp>
#include <assets/mesh_data.hpp>
#include <core/export.hpp>
#include <core/math/vec2.hpp>
#include <core/math/vec3.hpp>

namespace assets
{
    /**
     * @brief A square grid of 16-bit height samples, row-major, its first
     *        row along the terrain's +Y edge and its first column along its
     *        -X edge (see the file comment).
     */
    struct ALPHA_API heightmap
    {
        /** @brief The samples along each side; at least 2 for a heightmap that holds any. */
        uint32_t resolution{0};

        /** @brief @ref resolution × @ref resolution samples, 0 the bottom of the terrain and 65535 its top. */
        std::vector<uint16_t> samples;
        /**
         * @brief The samples one step beyond each edge, empty for none:
         *        @ref resolution each for the column west of the first
         *        column, the column east of the last, the row north of the
         *        first and the row south of the last, in that order, each
         *        from its first row or column.
         *
         * A tile of a terrain cut into tiles (assets/terrain_tiles.hpp)
         * carries its neighbours' samples here, so its normals along an edge
         * it shares are the ones its neighbour finds there.
         */
        std::vector<uint16_t> apron;

        /** @brief Whether the heightmap holds a grid of at least 2 × 2 samples. */
        bool valid() const noexcept
        {
            return resolution >= 2 && samples.size() == static_cast<std::size_t>(resolution) * resolution;
        }

        /** @brief The sample at (@p column, @p row), each clamped to the grid. */
        uint16_t at(uint32_t column, uint32_t row) const noexcept;

        /**
         * @brief The height at (@p column, @p row), in sample units and
         *        clamped to the grid, in [0, 1]: interpolated across the
         *        triangle of its cell it lies in, each cell split along its
         *        diagonal from (column, row) to (column + 1, row + 1), as
         *        the terrain's tiles are (@ref build_terrain_tile).
         */
        float sample(float column, float row) const noexcept;

        /** @brief Whether the heightmap carries the samples beyond its edges (@ref apron). */
        bool has_apron() const noexcept
        {
            return valid() && apron.size() == static_cast<std::size_t>(resolution) * 4u;
        }

        /**
         * @brief The sample at (@p column, @p row), each in [-1, resolution]:
         *        a sample beyond an edge from the @ref apron (a corner from
         *        the nearer of its two), or the nearest edge sample without
         *        one.
         */
        uint16_t at_beyond(int64_t column, int64_t row) const noexcept;

        /**
         * @brief @ref sample over the grid widened by the @ref apron, each
         *        coordinate clamped to [-1, resolution]; @ref sample when the
         *        heightmap has none.
         */
        float sample_beyond(float column, float row) const noexcept;
    };

    /**
     * @brief @p padded, a grid of (n + 2)² samples, as a heightmap of its
     *        inner n² samples with its outer ring as the @ref heightmap::apron:
     *        the form a tile's heightmap file is written in. Nothing for a
     *        padded grid smaller than 4 × 4.
     */
    ALPHA_API std::optional<heightmap> unpad_heightmap(const heightmap& padded);

    /**
     * @brief @p heights with its @ref heightmap::apron as a ring around it,
     *        a grid of (n + 2)² samples, the corners repeating their nearer
     *        edge's; the edge samples repeated where it has no apron. The
     *        inverse of @ref unpad_heightmap.
     */
    ALPHA_API heightmap pad_heightmap(const heightmap& heights);

    /** @brief Whether @p file_name names a raw heightmap (@c .r16), as opposed to a PNG one. */
    ALPHA_API bool is_raw_heightmap(std::string_view file_name);

    /**
     * @brief Decodes the heightmap file @p bytes, named @p file_name, whose
     *        extension picks the format: @c .r16, raw little-endian 16-bit
     *        samples of a square grid, its side the square root of the
     *        sample count; anything else a PNG of 16 bits per sample (or 8,
     *        each sample scaled to 16) and any colour type, whose first
     *        channel, or luminance, is the height.
     *
     * @return the heightmap, or nothing, with @p error saying why, when the
     *         file is not one or its grid is not square, or smaller than
     *         2 × 2.
     */
    ALPHA_API std::optional<heightmap>
    decode_heightmap(std::span<const std::byte> bytes, std::string_view file_name, std::string& error);

    /**
     * @brief The bytes of @p heights as a file named @p file_name, in the
     *        format its extension picks as @ref decode_heightmap reads it:
     *        raw little-endian samples for @c .r16, else a 16-bit greyscale
     *        PNG (assets/png_encode.hpp); empty for an invalid heightmap.
     */
    ALPHA_API std::vector<std::byte> encode_heightmap(const heightmap& heights, std::string_view file_name);

    /** @brief Whether the splat map texel @p texel is a hole: its four weights are all 0. */
    constexpr bool is_terrain_hole(const color& texel) noexcept
    {
        return texel.r == 0 && texel.g == 0 && texel.b == 0 && texel.a == 0;
    }

    /**
     * @brief A heightmap placed as a terrain: @ref size metres across,
     *        centred on the origin, and @ref height_scale metres from its
     *        lowest sample value to its highest (see the file comment).
     *
     * A view: it names the heightmap and keeps no copy, so the heightmap
     * outlives it. Positions are in the terrain's own space (its node's),
     * in metres.
     */
    struct ALPHA_API terrain_heightfield
    {
        const heightmap* heights{nullptr};
        float size{0.0f};
        float height_scale{0.0f};
        /**
         * @brief The edges it shares with another terrain's, of
         *        @ref terrain_edge: a tile of a terrain cut into tiles
         *        (assets/terrain_tiles.hpp), whose tiles hang a skirt along
         *        them as along an edge inside the terrain.
         */
        uint8_t joined_edges{0};

        /** @brief Whether the view names a valid heightmap over a positive size. */
        bool valid() const noexcept;

        /** @brief The distance between two neighbouring samples, in metres; 0 for an invalid view. */
        float spacing() const noexcept;

        /** @brief Whether (@p x, @p y) lies on the terrain, its edges included. */
        bool contains(float x, float y) const noexcept;

        /** @brief The texture coordinate of the point (@p x, @p y), in [0, 1] on the terrain. */
        core::math::vec2 uv(float x, float y) const noexcept;

        /**
         * @brief The height of the surface at (@p x, @p y), interpolated
         *        across the triangle of the heightmap's cell it lies in
         *        (@ref heightmap::sample), so on the surface the finest
         *        tiles draw (a point off the terrain takes its nearest
         *        edge's height); 0 for an invalid view.
         */
        float height(float x, float y) const noexcept;

        /**
         * @brief @ref height, a point up to a sample spacing off the terrain
         *        taking the heightmap's samples beyond its edges
         *        (@ref heightmap::sample_beyond) where it has them.
         */
        float height_beyond(float x, float y) const noexcept;

        /**
         * @brief The unit normal of the surface at (@p x, @p y), from the
         *        heights a sample spacing to either side, kept on the terrain
         *        but across an edge it shares with another
         *        (@ref joined_edges) where the heightmap carries the samples
         *        beyond its edges (@ref heightmap::apron); +Z for an invalid
         *        view.
         */
        core::math::vec3 normal(float x, float y) const noexcept;
    };

    /** @brief The edges of a @ref terrain_tile, as @ref terrain_tile::skirt_edges names them. */
    namespace terrain_edge
    {
        inline constexpr uint8_t west = 1u;  ///< The tile's -X edge.
        inline constexpr uint8_t east = 2u;  ///< The tile's +X edge.
        inline constexpr uint8_t south = 4u; ///< The tile's -Y edge.
        inline constexpr uint8_t north = 8u; ///< The tile's +Y edge.
        inline constexpr uint8_t all = 15u;
    } // namespace terrain_edge

    /** @brief A square piece of a terrain, and how finely it is drawn. */
    struct terrain_tile
    {
        /** @brief The tile's -X, -Y corner, in the terrain's space. */
        float min_x{0.0f};
        float min_y{0.0f};

        /** @brief The tile's side, in metres. */
        float extent{0.0f};

        /** @brief The quads along each side; at least 1. */
        uint32_t quads{32};

        /**
         * @brief How far below its edges the tile's skirt hangs, in metres:
         *        a strip down from each edge in @ref skirt_edges that hides
         *        the cracks where it meets a tile drawn at another level of
         *        detail. 0 for none.
         */
        float skirt{0.0f};

        /** @brief The edges with a skirt, of @ref terrain_edge. */
        uint8_t skirt_edges{terrain_edge::all};
    };

    /**
     * @brief The mesh of @p tile of @p field: a grid of
     *        (@c quads + 1)² vertices across it, each at the surface's height
     *        there, with its normal and texture coordinate
     *        (@ref terrain_heightfield), and the skirts @p tile asks for,
     *        hanging @c skirt metres straight down from its edges, facing
     *        out, with their edge's normals and texture coordinates.
     *
     * The vertices are @c vertex_position_uv_normal, in the terrain's
     * space; every triangle winds counter-clockwise seen from above (from
     * outside, for a skirt), and each quad is split along the diagonal from
     * its -X, +Y corner to its +X, -Y corner, the diagonal Jolt's height
     * field shape splits a heightmap cell along, so a tile drawn at the
     * heightmap's own resolution is that shape's surface. The mesh
     * carries its bounds; it is empty for an invalid @p field or a tile
     * with no extent.
     */
    ALPHA_API mesh_data build_terrain_tile(const terrain_heightfield& field, const terrain_tile& tile);
} // namespace assets
