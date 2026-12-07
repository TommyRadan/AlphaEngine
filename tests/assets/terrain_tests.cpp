// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include <assets/terrain.hpp>
#include <assets/vertex.hpp>
#include <core/math/math.hpp>

namespace
{
    std::vector<std::byte> raw_bytes(const std::vector<uint16_t>& samples)
    {
        std::vector<std::byte> bytes;
        for (const uint16_t sample : samples)
        {
            bytes.push_back(static_cast<std::byte>(sample & 0xFFu));
            bytes.push_back(static_cast<std::byte>(sample >> 8u));
        }
        return bytes;
    }

    assets::heightmap grid(uint32_t resolution, const std::vector<uint16_t>& samples)
    {
        assets::heightmap heights;
        heights.resolution = resolution;
        heights.samples = samples;
        return heights;
    }

    const assets::vertex_position_uv_normal& vertex_at(const assets::mesh_data& mesh, uint32_t index)
    {
        return reinterpret_cast<const assets::vertex_position_uv_normal*>(mesh.vertex_bytes.data())[index];
    }

    uint32_t vertex_count(const assets::mesh_data& mesh)
    {
        return static_cast<uint32_t>(mesh.vertex_bytes.size() / sizeof(assets::vertex_position_uv_normal));
    }
} // namespace

TEST_CASE("terrain: a raw heightmap reads as the little-endian samples of a square grid")
{
    std::string error;
    const std::vector<uint16_t> samples{0, 1, 2, 300, 65535, 5, 6, 7, 8};
    const std::optional<assets::heightmap> heights =
        assets::decode_heightmap(raw_bytes(samples), "terrain/island.R16", error);
    REQUIRE(heights.has_value());
    CHECK(heights->resolution == 3);
    CHECK(heights->samples == samples);
    CHECK(heights->at(1, 1) == 65535);
    CHECK(heights->at(7, 0) == 2);

    // An odd size, a count that is not a square, and too few samples are not heightmaps.
    std::vector<std::byte> odd = raw_bytes(samples);
    odd.pop_back();
    CHECK_FALSE(assets::decode_heightmap(odd, "a.r16", error).has_value());
    CHECK_FALSE(error.empty());
    CHECK_FALSE(assets::decode_heightmap(raw_bytes({1, 2, 3}), "a.r16", error).has_value());
    CHECK_FALSE(assets::decode_heightmap(raw_bytes({1}), "a.r16", error).has_value());
}

TEST_CASE("terrain: a heightmap writes and reads back in either format as its file name picks")
{
    const assets::heightmap heights = grid(4, {0, 1, 255, 256, 1000, 30000, 65534, 65535, 7, 8, 9, 10, 11, 12, 13, 14});
    std::string error;
    for (const char* name : {"terrain/height.heightmap.png", "terrain/height.r16"})
    {
        INFO(name);
        const std::vector<std::byte> file = assets::encode_heightmap(heights, name);
        REQUIRE_FALSE(file.empty());
        const std::optional<assets::heightmap> read = assets::decode_heightmap(file, name, error);
        REQUIRE(read.has_value());
        CHECK(read->resolution == heights.resolution);
        CHECK(read->samples == heights.samples);
    }
    CHECK(assets::is_raw_heightmap("x/Y.R16"));
    CHECK_FALSE(assets::is_raw_heightmap("x/y.heightmap.png"));
    CHECK(assets::encode_heightmap(assets::heightmap{}, "a.r16").empty());
}

TEST_CASE("terrain: the heightfield puts the first row on the +Y edge and interpolates across each cell's triangles")
{
    // The +Y edge rises from 0 at -X to the top at +X; the -Y edge is flat.
    const assets::heightmap heights = grid(2, {0, 65535, 0, 0});
    const assets::terrain_heightfield field{&heights, 10.0f, 20.0f};
    REQUIRE(field.valid());
    CHECK(field.spacing() == doctest::Approx(10.0f));
    CHECK(field.height(5.0f, 5.0f) == doctest::Approx(20.0f));
    CHECK(field.height(-5.0f, 5.0f) == doctest::Approx(0.0f));
    CHECK(field.height(5.0f, -5.0f) == doctest::Approx(0.0f));
    // The cell splits along its diagonal from the -X, +Y corner to the +X, -Y one, both at 0.
    CHECK(field.height(0.0f, 0.0f) == doctest::Approx(0.0f));
    CHECK(field.height(2.5f, 2.5f) == doctest::Approx(10.0f));
    CHECK(field.height(-2.5f, -2.5f) == doctest::Approx(0.0f));
    // Off the terrain, the nearest edge's height.
    CHECK(field.height(50.0f, 50.0f) == doctest::Approx(20.0f));

    const core::math::vec2 corner = field.uv(-5.0f, 5.0f);
    CHECK(corner.x == doctest::Approx(0.0f));
    CHECK(corner.y == doctest::Approx(0.0f));
    const core::math::vec2 opposite = field.uv(5.0f, -5.0f);
    CHECK(opposite.x == doctest::Approx(1.0f));
    CHECK(opposite.y == doctest::Approx(1.0f));
    CHECK(field.contains(5.0f, -5.0f));
    CHECK_FALSE(field.contains(5.1f, 0.0f));

    CHECK_FALSE((assets::terrain_heightfield{&heights, 0.0f, 1.0f}).valid());
    CHECK_FALSE((assets::terrain_heightfield{nullptr, 10.0f, 1.0f}).valid());
}

TEST_CASE("terrain: the normal leans away from the slope")
{
    // Rising along +X: 0, half, top in every row.
    const assets::heightmap heights = grid(3, {0, 32768, 65535, 0, 32768, 65535, 0, 32768, 65535});
    const assets::terrain_heightfield field{&heights, 2.0f, 2.0f};
    const core::math::vec3 normal = field.normal(0.0f, 0.0f);
    // A slope of 1 along +X: the normal is (-1, 0, 1) / sqrt(2).
    CHECK(normal.x == doctest::Approx(-0.7071f).epsilon(0.01));
    CHECK(normal.y == doctest::Approx(0.0f));
    CHECK(normal.z == doctest::Approx(0.7071f).epsilon(0.01));
}

TEST_CASE("terrain: a tile's mesh covers its square, faces up and hangs a skirt from the edges it asks for")
{
    const assets::heightmap heights = grid(3, {65535, 0, 0, 0, 0, 0, 0, 0, 0});
    const assets::terrain_heightfield field{&heights, 8.0f, 4.0f};
    assets::terrain_tile tile{};
    tile.min_x = -4.0f;
    tile.min_y = -4.0f;
    tile.extent = 8.0f;
    tile.quads = 4;
    tile.skirt = 0.0f;

    const assets::mesh_data bare = assets::build_terrain_tile(field, tile);
    CHECK(bare.format == assets::vertex_format::position_uv_normal);
    CHECK(vertex_count(bare) == 25);
    CHECK(bare.indices.size() == 4u * 4u * 6u);
    REQUIRE(bare.bounds.has_value());
    CHECK(bare.bounds->min.x == doctest::Approx(-4.0f));
    CHECK(bare.bounds->max.y == doctest::Approx(4.0f));
    CHECK(bare.bounds->max.z == doctest::Approx(4.0f));
    // Every triangle winds counter-clockwise seen from above.
    for (std::size_t i = 0; i < bare.indices.size(); i += 3)
    {
        const core::math::vec3 a = vertex_at(bare, bare.indices[i]).pos;
        const core::math::vec3 b = vertex_at(bare, bare.indices[i + 1]).pos;
        const core::math::vec3 c = vertex_at(bare, bare.indices[i + 2]).pos;
        CHECK(core::math::cross(b - a, c - a).z > 0.0f);
    }
    // The first row of the grid lies along -Y, at the heightmap's last row.
    CHECK(vertex_at(bare, 0).uv.y == doctest::Approx(1.0f));
    CHECK(vertex_at(bare, 24).pos.z == doctest::Approx(0.0f));
    CHECK(vertex_at(bare, 20).pos.z == doctest::Approx(4.0f));

    // Each quad is split along its -X, +Y to +X, -Y diagonal.
    const uint32_t row = 5;
    CHECK(bare.indices[0] == 0u);
    CHECK(bare.indices[1] == 1u);
    CHECK(bare.indices[2] == row);
    CHECK(bare.indices[3] == 1u);
    CHECK(bare.indices[4] == row + 1u);
    CHECK(bare.indices[5] == row);

    tile.skirt = 2.0f;
    tile.skirt_edges = assets::terrain_edge::west | assets::terrain_edge::north;
    const assets::mesh_data skirted = assets::build_terrain_tile(field, tile);
    CHECK(vertex_count(skirted) == 25u + 2u * 5u);
    CHECK(skirted.indices.size() == bare.indices.size() + 2u * 4u * 6u);
    REQUIRE(skirted.bounds.has_value());
    CHECK(skirted.bounds->min.z == doctest::Approx(-2.0f));
    // Every skirt triangle faces out of the tile.
    for (std::size_t i = bare.indices.size(); i < skirted.indices.size(); i += 3)
    {
        const core::math::vec3 a = vertex_at(skirted, skirted.indices[i]).pos;
        const core::math::vec3 b = vertex_at(skirted, skirted.indices[i + 1]).pos;
        const core::math::vec3 c = vertex_at(skirted, skirted.indices[i + 2]).pos;
        const core::math::vec3 facing = core::math::cross(b - a, c - a);
        const core::math::vec3 centre = (a + b + c) * (1.0f / 3.0f);
        CHECK(core::math::dot(facing, core::math::vec3{centre.x, centre.y, 0.0f}) > 0.0f);
    }

    CHECK(assets::build_terrain_tile(assets::terrain_heightfield{}, tile).vertex_bytes.empty());
    tile.extent = 0.0f;
    CHECK(assets::build_terrain_tile(field, tile).vertex_bytes.empty());
}

TEST_CASE("terrain: a splat map texel with all four weights 0 is a hole")
{
    CHECK(assets::is_terrain_hole(assets::color{0, 0, 0, 0}));
    CHECK_FALSE(assets::is_terrain_hole(assets::color{0, 0, 0, 1}));
    CHECK_FALSE(assets::is_terrain_hole(assets::color{255, 0, 0, 0}));
}
