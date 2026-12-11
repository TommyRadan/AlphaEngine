// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <assets/terrain_tiles.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>

namespace
{
    // @p value as a whole number when it is one within a millionth of 1, else nothing.
    std::optional<int64_t> whole(double value)
    {
        const double rounded = std::round(value);
        if (!std::isfinite(value) || std::abs(value - rounded) > 1e-6)
        {
            return std::nullopt;
        }
        return static_cast<int64_t>(rounded);
    }
} // namespace

std::optional<assets::terrain_tiling> assets::plan_terrain_tiles(const heightmap& heights,
                                                                 const image* splat,
                                                                 double size,
                                                                 const core::math::dvec3& centre,
                                                                 double cell_size,
                                                                 std::string& error)
{
    if (!heights.valid())
    {
        error = "it has no valid heightmap";
        return std::nullopt;
    }
    if (!(size > 0.0) || !(cell_size > 0.0))
    {
        error = "its size and its grid's cell size must be positive";
        return std::nullopt;
    }
    const std::optional<int64_t> tiles = whole(size / cell_size);
    if (!tiles || *tiles < 1)
    {
        error = "its size, " + std::to_string(size) + " m, is not a whole number of its grid's " +
                std::to_string(cell_size) + " m cells";
        return std::nullopt;
    }
    const std::optional<int64_t> first_column = whole((centre.x - size * 0.5) / cell_size);
    const std::optional<int64_t> first_row = whole((centre.y - size * 0.5) / cell_size);
    if (!first_column || !first_row)
    {
        error = "its -X, -Y corner does not lie on a corner of its grid's cells";
        return std::nullopt;
    }
    const auto count = static_cast<uint32_t>(*tiles);
    if ((heights.resolution - 1u) % count != 0u)
    {
        error = "its heightmap's " + std::to_string(heights.resolution - 1u) + " cells do not divide into " +
                std::to_string(count) + " tiles";
        return std::nullopt;
    }
    if (splat != nullptr && splat->get_pixels() != nullptr &&
        (splat->get_width() % count != 0u || splat->get_height() % count != 0u))
    {
        error = "its splat map's " + std::to_string(splat->get_width()) + " x " + std::to_string(splat->get_height()) +
                " texels do not divide into " + std::to_string(count) + " tiles";
        return std::nullopt;
    }
    return terrain_tiling{count, *first_column, *first_row, cell_size};
}

assets::terrain_tile_cut assets::cut_terrain_tile(const heightmap& heights,
                                                  const image* splat,
                                                  const terrain_tiling& tiling,
                                                  const core::math::dvec3& centre,
                                                  uint32_t column,
                                                  uint32_t row)
{
    terrain_tile_cut tile;
    tile.column = column;
    tile.row = row;
    tile.cell_column = tiling.first_column + column;
    tile.cell_row = tiling.first_row + row;
    const uint32_t count = std::max(tiling.tiles, 1u);
    const double size = tiling.cell_size * count;
    tile.centre = core::math::dvec3{centre.x - size * 0.5 + (column + 0.5) * tiling.cell_size,
                                    centre.y - size * 0.5 + (row + 0.5) * tiling.cell_size,
                                    centre.z};
    tile.joined_edges =
        static_cast<uint8_t>((column > 0u ? terrain_edge::west : 0u) | (column + 1u < count ? terrain_edge::east : 0u) |
                             (row > 0u ? terrain_edge::south : 0u) | (row + 1u < count ? terrain_edge::north : 0u));
    // The heightmap's first row lies along the terrain's +Y edge, so the tile
    // of row r from the -Y edge starts (count - 1 - r) tiles down.
    const uint32_t from_top = count - 1u - row;
    tile.uv_offset = core::math::vec2{static_cast<float>(column) / static_cast<float>(count),
                                      static_cast<float>(from_top) / static_cast<float>(count)};
    tile.uv_scale = 1.0f / static_cast<float>(count);

    const uint32_t cells = (heights.resolution - 1u) / count;
    const auto first_column = static_cast<int64_t>(column) * cells;
    const auto first_row = static_cast<int64_t>(from_top) * cells;
    const auto last = static_cast<int64_t>(heights.resolution) - 1;
    // A sample of the whole heightmap, continued linearly past its border.
    const auto whole_sample = [&heights, last](int64_t c, int64_t r) -> uint16_t
    {
        const int64_t inside_c = std::clamp<int64_t>(c, 0, last);
        const int64_t inside_r = std::clamp<int64_t>(r, 0, last);
        if (inside_c == c && inside_r == r)
        {
            return heights.at(static_cast<uint32_t>(c), static_cast<uint32_t>(r));
        }
        const int64_t mirror_c = std::clamp<int64_t>(inside_c + (inside_c - c), 0, last);
        const int64_t mirror_r = std::clamp<int64_t>(inside_r + (inside_r - r), 0, last);
        const int64_t value =
            2 * static_cast<int64_t>(heights.at(static_cast<uint32_t>(inside_c), static_cast<uint32_t>(inside_r))) -
            heights.at(static_cast<uint32_t>(mirror_c), static_cast<uint32_t>(mirror_r));
        return static_cast<uint16_t>(std::clamp<int64_t>(value, 0, 65535));
    };
    const uint32_t resolution = cells + 1u;
    tile.heights.resolution = resolution;
    tile.heights.samples.resize(static_cast<std::size_t>(resolution) * resolution);
    for (uint32_t r = 0; r < resolution; ++r)
    {
        for (uint32_t c = 0; c < resolution; ++c)
        {
            tile.heights.samples[static_cast<std::size_t>(r) * resolution + c] =
                whole_sample(first_column + c, first_row + r);
        }
    }
    tile.heights.apron.resize(static_cast<std::size_t>(resolution) * 4u);
    for (uint32_t i = 0; i < resolution; ++i)
    {
        tile.heights.apron[i] = whole_sample(first_column - 1, first_row + i);
        tile.heights.apron[resolution + i] = whole_sample(first_column + resolution, first_row + i);
        tile.heights.apron[2u * resolution + i] = whole_sample(first_column + i, first_row - 1);
        tile.heights.apron[3u * resolution + i] = whole_sample(first_column + i, first_row + resolution);
    }

    if (splat != nullptr && splat->get_pixels() != nullptr)
    {
        const uint32_t width = splat->get_width() / count;
        const uint32_t height = splat->get_height() / count;
        tile.splat = image{width, height, color{}};
        for (uint32_t y = 0; y < height; ++y)
        {
            for (uint32_t x = 0; x < width; ++x)
            {
                tile.splat.set_pixel(x, y, splat->get_pixel(column * width + x, from_top * height + y));
            }
        }
    }
    return tile;
}
