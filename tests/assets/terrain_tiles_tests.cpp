// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cmath>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include <assets/image.hpp>
#include <assets/terrain.hpp>
#include <assets/terrain_tiles.hpp>
#include <core/math/dvec3.hpp>
#include <core/math/vec3.hpp>

namespace
{
    // A heightmap of rolling hills, @p resolution samples across, every sample different from its neighbours.
    assets::heightmap hills(uint32_t resolution)
    {
        assets::heightmap heights;
        heights.resolution = resolution;
        heights.samples.resize(static_cast<std::size_t>(resolution) * resolution);
        for (uint32_t row = 0; row < resolution; ++row)
        {
            for (uint32_t column = 0; column < resolution; ++column)
            {
                const double value = 0.5 + 0.25 * std::sin(column * 0.37) * std::cos(row * 0.23) + 0.002 * column;
                heights.samples[static_cast<std::size_t>(row) * resolution + column] =
                    static_cast<uint16_t>(std::lround(value * 40000.0));
            }
        }
        return heights;
    }

    // A splat map whose every texel names its own place.
    assets::image numbered_splat(uint32_t width, uint32_t height)
    {
        assets::image splat{width, height, assets::color{}};
        for (uint32_t y = 0; y < height; ++y)
        {
            for (uint32_t x = 0; x < width; ++x)
            {
                splat.set_pixel(x, y, assets::color{static_cast<uint8_t>(x), static_cast<uint8_t>(y), 7, 255});
            }
        }
        return splat;
    }

    void check_close(const core::math::vec3& a, const core::math::vec3& b)
    {
        CHECK(a.x == doctest::Approx(b.x).epsilon(1e-4));
        CHECK(a.y == doctest::Approx(b.y).epsilon(1e-4));
        CHECK(a.z == doctest::Approx(b.z).epsilon(1e-4));
    }
} // namespace

TEST_CASE("terrain tiles: a terrain on its grid plans one tile per cell, and one off it is refused")
{
    const assets::heightmap heights = hills(61);
    std::string error;
    // 300 m across, its corner at (-100, 0): tiles of 100 m from cell (-1, 0).
    const std::optional<assets::terrain_tiling> tiling =
        assets::plan_terrain_tiles(heights, nullptr, 300.0, core::math::dvec3{50.0, 150.0, 4.0}, 100.0, error);
    REQUIRE(tiling.has_value());
    CHECK(tiling->tiles == 3u);
    CHECK(tiling->first_column == -1);
    CHECK(tiling->first_row == 0);

    // A heightmap whose 65 cells do not divide into 3 tiles.
    CHECK_FALSE(assets::plan_terrain_tiles(hills(66), nullptr, 300.0, core::math::dvec3{50.0, 150.0, 0.0}, 100.0, error)
                    .has_value());
    CHECK(error.find("divide") != std::string::npos);
    // Its corner off the cells' corners.
    CHECK_FALSE(assets::plan_terrain_tiles(heights, nullptr, 300.0, core::math::dvec3{55.0, 150.0, 0.0}, 100.0, error)
                    .has_value());
    CHECK(error.find("corner") != std::string::npos);
    // Its side not a whole number of cells.
    CHECK_FALSE(assets::plan_terrain_tiles(heights, nullptr, 250.0, core::math::dvec3{25.0, 125.0, 0.0}, 100.0, error)
                    .has_value());
    // A splat map that does not divide.
    const assets::image splat = numbered_splat(10, 9);
    CHECK_FALSE(assets::plan_terrain_tiles(heights, &splat, 300.0, core::math::dvec3{50.0, 150.0, 0.0}, 100.0, error)
                    .has_value());
}

TEST_CASE("terrain tiles: neighbouring tiles have the whole terrain's heights and the same normals along their edge")
{
    const assets::heightmap heights = hills(97);
    // 192 m across, centred on (32, 32): its -X, -Y corner on the corner of cell (-1, -1).
    const core::math::dvec3 centre{32.0, 32.0, 0.0};
    std::string error;
    const std::optional<assets::terrain_tiling> tiling =
        assets::plan_terrain_tiles(heights, nullptr, 192.0, centre, 64.0, error);
    REQUIRE(tiling.has_value());
    REQUIRE(tiling->tiles == 3u);
    const assets::terrain_heightfield whole{&heights, 192.0f, 50.0f};

    std::vector<assets::terrain_tile_cut> tiles;
    for (uint32_t row = 0; row < 3; ++row)
    {
        for (uint32_t column = 0; column < 3; ++column)
        {
            tiles.push_back(assets::cut_terrain_tile(heights, nullptr, *tiling, centre, column, row));
        }
    }
    const auto tile_at = [&tiles](uint32_t column, uint32_t row) -> const assets::terrain_tile_cut&
    { return tiles[row * 3u + column]; };
    CHECK(tile_at(0, 0).heights.resolution == 33u);
    CHECK(tile_at(0, 0).heights.has_apron());
    CHECK(tile_at(1, 1).joined_edges == assets::terrain_edge::all);
    CHECK(tile_at(0, 0).joined_edges == (assets::terrain_edge::east | assets::terrain_edge::north));
    CHECK(tile_at(1, 1).centre.x == doctest::Approx(32.0));
    CHECK(tile_at(2, 2).centre.x == doctest::Approx(96.0));
    CHECK(tile_at(2, 2).centre.y == doctest::Approx(96.0));
    // The -X, -Y tile starts two thirds down the whole terrain's texture space.
    CHECK(tile_at(0, 0).uv_offset.y == doctest::Approx(2.0f / 3.0f));
    CHECK(tile_at(0, 0).uv_scale == doctest::Approx(1.0f / 3.0f));

    // A tile's surface, in the world: its heightfield placed at its centre.
    const auto surface = [](const assets::terrain_tile_cut& tile, double x, double y)
    {
        const assets::terrain_heightfield field{&tile.heights, 64.0f, 50.0f, tile.joined_edges};
        const auto local_x = static_cast<float>(x - tile.centre.x);
        const auto local_y = static_cast<float>(y - tile.centre.y);
        return std::pair{field.height(local_x, local_y), field.normal(local_x, local_y)};
    };
    // Along every edge two tiles share, at every sample: the same heights and normals, and the whole terrain's.
    for (uint32_t i = 0; i <= 32; ++i)
    {
        const double along = 2.0 * i;
        CAPTURE(along);
        // The edge x = 64 between the middle column and the east one, in the middle row (y from 0 to 64).
        const auto [west_height, west_normal] = surface(tile_at(1, 1), 64.0, along);
        const auto [east_height, east_normal] = surface(tile_at(2, 1), 64.0, along);
        CHECK(west_height == doctest::Approx(east_height));
        check_close(west_normal, east_normal);
        CHECK(west_height == doctest::Approx(whole.height(32.0f, static_cast<float>(along - 32.0))));
        check_close(west_normal, whole.normal(32.0f, static_cast<float>(along - 32.0)));
        // The edge y = 0 between the middle row and the south one, in the middle column (x from 0 to 64).
        const auto [north_height, north_normal] = surface(tile_at(1, 1), along, 0.0);
        const auto [south_height, south_normal] = surface(tile_at(1, 0), along, 0.0);
        CHECK(north_height == doctest::Approx(south_height));
        check_close(north_normal, south_normal);
        check_close(north_normal, whole.normal(static_cast<float>(along - 32.0), -32.0f));
    }

    // The tiles' meshes at the heightmap's own resolution meet vertex for vertex along the shared edge.
    const auto edge_vertices = [](const assets::terrain_tile_cut& tile, float x)
    {
        const assets::terrain_heightfield field{&tile.heights, 64.0f, 50.0f, tile.joined_edges};
        std::vector<core::math::vec3> found;
        for (uint32_t i = 0; i <= 32; ++i)
        {
            const float y = -32.0f + 2.0f * static_cast<float>(i);
            found.push_back(core::math::vec3{field.height(x, y), field.normal(x, y).x, field.normal(x, y).z});
        }
        return found;
    };
    const std::vector<core::math::vec3> west = edge_vertices(tile_at(0, 1), 32.0f);
    const std::vector<core::math::vec3> east = edge_vertices(tile_at(1, 1), -32.0f);
    REQUIRE(west.size() == east.size());
    for (std::size_t i = 0; i < west.size(); ++i)
    {
        check_close(west[i], east[i]);
    }
}

TEST_CASE("terrain tiles: a tile's splat map is the whole one's texels over its square")
{
    const assets::heightmap heights = hills(33);
    const assets::image splat = numbered_splat(8, 8);
    std::string error;
    const std::optional<assets::terrain_tiling> tiling =
        assets::plan_terrain_tiles(heights, &splat, 20.0, core::math::dvec3{0.0, 0.0, 0.0}, 10.0, error);
    REQUIRE(tiling.has_value());
    // The +X, -Y tile: the right half of the map's lower half, its first row along the tile's +Y edge.
    const assets::terrain_tile_cut tile =
        assets::cut_terrain_tile(heights, &splat, *tiling, core::math::dvec3{0.0, 0.0, 0.0}, 1, 0);
    REQUIRE(tile.splat.get_width() == 4u);
    REQUIRE(tile.splat.get_height() == 4u);
    CHECK(tile.splat.get_pixel(0, 0).r == 4);
    CHECK(tile.splat.get_pixel(0, 0).g == 4);
    CHECK(tile.splat.get_pixel(3, 3).r == 7);
    CHECK(tile.splat.get_pixel(3, 3).g == 7);
    CHECK(tile.uv_offset.x == doctest::Approx(0.5f));
    CHECK(tile.uv_offset.y == doctest::Approx(0.5f));
}

TEST_CASE("terrain tiles: a heightmap with its apron pads into one file and reads back from it")
{
    const assets::heightmap heights = hills(17);
    std::string error;
    const std::optional<assets::terrain_tiling> tiling =
        assets::plan_terrain_tiles(heights, nullptr, 32.0, core::math::dvec3{0.0, 0.0, 0.0}, 16.0, error);
    REQUIRE(tiling.has_value());
    const assets::terrain_tile_cut tile =
        assets::cut_terrain_tile(heights, nullptr, *tiling, core::math::dvec3{0.0, 0.0, 0.0}, 0, 1);
    const assets::heightmap padded = assets::pad_heightmap(tile.heights);
    CHECK(padded.resolution == tile.heights.resolution + 2u);
    CHECK_FALSE(padded.has_apron());
    const std::vector<std::byte> bytes = assets::encode_heightmap(padded, "tile.heightmap.r16");
    const std::optional<assets::heightmap> decoded = assets::decode_heightmap(bytes, "tile.heightmap.r16", error);
    REQUIRE(decoded.has_value());
    const std::optional<assets::heightmap> back = assets::unpad_heightmap(*decoded);
    REQUIRE(back.has_value());
    CHECK(back->resolution == tile.heights.resolution);
    CHECK(back->samples == tile.heights.samples);
    CHECK(back->apron == tile.heights.apron);
    // Its east edge's apron is its neighbour's column past their shared one.
    CHECK(back->at_beyond(static_cast<int64_t>(back->resolution), 3) == heights.at(9, 3));
}

TEST_CASE("terrain tiles: along the whole terrain's border a tile's normals are the whole terrain's, however steep")
{
    // A ramp from the bottom of the range to its top across the terrain, so a border continued past it would leave
    // the range.
    assets::heightmap heights;
    heights.resolution = 33;
    for (uint32_t row = 0; row < 33; ++row)
    {
        for (uint32_t column = 0; column < 33; ++column)
        {
            heights.samples.push_back(static_cast<uint16_t>(column == 0 ? 0 : column == 32 ? 65535 : column * 2047));
        }
    }
    const core::math::dvec3 centre{0.0, 0.0, 0.0};
    std::string error;
    const std::optional<assets::terrain_tiling> tiling =
        assets::plan_terrain_tiles(heights, nullptr, 64.0, centre, 32.0, error);
    REQUIRE(tiling.has_value());
    const assets::terrain_heightfield whole{&heights, 64.0f, 200.0f};
    for (uint32_t column = 0; column < 2; ++column)
    {
        const assets::terrain_tile_cut tile = assets::cut_terrain_tile(heights, nullptr, *tiling, centre, column, 0);
        const assets::terrain_heightfield field{&tile.heights, 32.0f, 200.0f, tile.joined_edges};
        for (const float y : {-16.0f, 0.0f, 16.0f})
        {
            // The whole terrain's -X border lies on the west tile's west edge, its +X border on the east tile's east.
            const float x = column == 0 ? -16.0f : 16.0f;
            CAPTURE(column);
            CAPTURE(y);
            check_close(field.normal(x, y),
                        whole.normal(static_cast<float>(x + tile.centre.x), static_cast<float>(y + tile.centre.y)));
        }
    }
}
