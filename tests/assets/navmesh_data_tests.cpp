// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include <assets/asset_database.hpp>
#include <assets/cook.hpp>
#include <assets/navmesh_build.hpp>
#include <assets/navmesh_data.hpp>
#include <core/log.hpp>
#include <core/math/vec3.hpp>
#include <core/os/os.hpp>
#include <tests/support/test_support.hpp>

namespace
{
    namespace math = core::math;
    namespace navmesh = assets::navmesh;

    // A floor of 20 by 20 metres and a box on it, as triangles.
    navmesh::input_geometry floor_and_box()
    {
        navmesh::input_geometry geometry;
        const math::vec3 a{-10.0f, -10.0f, 0.0f};
        const math::vec3 b{10.0f, -10.0f, 0.0f};
        const math::vec3 c{10.0f, 10.0f, 0.0f};
        const math::vec3 d{-10.0f, 10.0f, 0.0f};
        geometry.add_triangle(a, b, c);
        geometry.add_triangle(a, c, d);
        const math::vec3 low{2.0f, 2.0f, 0.0f};
        const math::vec3 high{3.0f, 3.0f, 2.0f};
        geometry.add_triangle(
            math::vec3{low.x, low.y, high.z}, math::vec3{high.x, low.y, high.z}, math::vec3{high.x, high.y, high.z});
        geometry.add_triangle(
            math::vec3{low.x, low.y, high.z}, math::vec3{high.x, high.y, high.z}, math::vec3{low.x, high.y, high.z});
        return geometry;
    }

    navmesh::build_settings small_tiles()
    {
        navmesh::build_settings settings;
        settings.tile_size = 25; // 5 metres at 0.2 m a cell
        return settings;
    }

    // Every tile of @p layout built from @p geometry, as a bake holds them.
    navmesh::baked_mesh bake(const navmesh::input_geometry& geometry, const navmesh::build_settings& settings)
    {
        navmesh::baked_mesh baked;
        baked.settings = settings;
        baked.layout = navmesh::plan_tiles(geometry.bounds(), settings);
        const std::vector<std::uint64_t> signatures = navmesh::tile_signatures(geometry, settings, baked.layout);
        for (int z = 0; z < baked.layout.tiles_z; ++z)
        {
            for (int x = 0; x < baked.layout.tiles_x; ++x)
            {
                navmesh::baked_tile tile;
                tile.coordinate = navmesh::tile_coordinate{x, z};
                tile.signature = signatures[navmesh::tile_index(baked.layout, x, z)];
                tile.data = navmesh::build_tile(geometry, settings, baked.layout, tile.coordinate);
                baked.tiles.push_back(std::move(tile));
            }
        }
        return baked;
    }

    std::string refusal(const std::vector<std::byte>& bytes)
    {
        std::string error;
        CHECK_FALSE(navmesh::read_baked_mesh(bytes, error).has_value());
        return error;
    }
} // namespace

TEST_CASE("navmesh data: a tile's signature does not depend on the order of the triangles, and follows what it reads")
{
    const navmesh::input_geometry geometry = floor_and_box();
    const navmesh::build_settings settings = small_tiles();
    const navmesh::tiling layout = navmesh::plan_tiles(geometry.bounds(), settings);
    const std::vector<std::uint64_t> signatures = navmesh::tile_signatures(geometry, settings, layout);
    REQUIRE(signatures.size() == static_cast<std::size_t>(layout.tiles_x * layout.tiles_z));

    // The same triangles in the other order.
    navmesh::input_geometry reversed;
    for (std::size_t i = geometry.indices.size(); i >= 3; i -= 3)
    {
        reversed.add_triangle(geometry.vertices[geometry.indices[i - 3]],
                              geometry.vertices[geometry.indices[i - 2]],
                              geometry.vertices[geometry.indices[i - 1]]);
    }
    CHECK(navmesh::tile_signatures(reversed, settings, layout) == signatures);

    // Raising the box changes the tiles it reaches into, and only those.
    navmesh::input_geometry raised = geometry;
    // The floor's two triangles are the first six vertices.
    for (std::size_t i = 6; i < raised.vertices.size(); ++i)
    {
        raised.vertices[i].z += 0.5f;
    }
    const std::vector<std::uint64_t> moved = navmesh::tile_signatures(raised, settings, layout);
    std::size_t changed = 0;
    for (std::size_t i = 0; i < signatures.size(); ++i)
    {
        changed += signatures[i] != moved[i] ? 1 : 0;
    }
    CHECK(changed > 0);
    CHECK(changed <= 4);

    // A link changes the tile it starts in.
    navmesh::input_geometry linked = geometry;
    linked.links.push_back(navmesh::off_mesh_link{math::vec3{-8.0f, -8.0f, 0.0f}, math::vec3{-6.0f, -8.0f, 0.0f}});
    CHECK(navmesh::tile_signatures(linked, settings, layout) != signatures);
}

TEST_CASE("navmesh data: a baked mesh reads back as it was written")
{
    const navmesh::input_geometry geometry = floor_and_box();
    navmesh::baked_mesh baked = bake(geometry, small_tiles());
    baked.scene = "scenes/arena.scene.json";
    REQUIRE(std::any_of(
        baked.tiles.begin(), baked.tiles.end(), [](const navmesh::baked_tile& tile) { return tile.data.empty(); }));
    REQUIRE(std::any_of(
        baked.tiles.begin(), baked.tiles.end(), [](const navmesh::baked_tile& tile) { return !tile.data.empty(); }));

    const std::vector<std::byte> bytes = navmesh::write_baked_mesh(baked);
    std::string error;
    const std::optional<navmesh::baked_mesh> read = navmesh::read_baked_mesh(bytes, error);
    REQUIRE(read.has_value());
    CHECK(error.empty());
    CHECK(read->scene == baked.scene);
    CHECK(navmesh::same_settings(read->settings, baked.settings));
    CHECK(navmesh::same_tiling(read->layout, baked.layout));
    REQUIRE(read->tiles.size() == baked.tiles.size());
    for (std::size_t i = 0; i < baked.tiles.size(); ++i)
    {
        CHECK(read->tiles[i].coordinate == baked.tiles[i].coordinate);
        CHECK(read->tiles[i].signature == baked.tiles[i].signature);
        CHECK(read->tiles[i].data == baked.tiles[i].data);
    }
    CHECK(navmesh::write_baked_mesh(*read) == bytes);

    navmesh::build_settings other = baked.settings;
    other.agent_radius = 0.5f;
    CHECK_FALSE(navmesh::same_settings(other, baked.settings));
}

TEST_CASE("navmesh data: bytes that are not a whole baked mesh of this version are refused")
{
    const navmesh::baked_mesh baked = bake(floor_and_box(), small_tiles());
    const std::vector<std::byte> bytes = navmesh::write_baked_mesh(baked);

    CHECK_FALSE(refusal({}).empty());
    std::vector<std::byte> other_magic = bytes;
    other_magic[0] = std::byte{'X'};
    CHECK(refusal(other_magic) == "not a baked navigation mesh");

    std::vector<std::byte> other_version = bytes;
    other_version[4] = std::byte{99};
    CHECK(refusal(other_version).find("version 99") != std::string::npos);

    CHECK(refusal(std::vector<std::byte>(bytes.begin(), bytes.end() - 1)) == "the file is cut short");
    std::vector<std::byte> trailing = bytes;
    trailing.push_back(std::byte{0});
    CHECK(refusal(trailing) == "bytes follow the last tile");

    // A tile left out.
    navmesh::baked_mesh fewer = baked;
    fewer.tiles.pop_back();
    CHECK(refusal(navmesh::write_baked_mesh(fewer)) == "it lacks some of its tiling's tiles");

    // A tile given twice.
    navmesh::baked_mesh twice = baked;
    twice.tiles.back().coordinate = twice.tiles.front().coordinate;
    CHECK(refusal(navmesh::write_baked_mesh(twice)).find("given twice") != std::string::npos);

    // A tile whose Detour data is another tile's.
    navmesh::baked_mesh swapped = baked;
    const auto walkable = std::find_if(
        swapped.tiles.begin(), swapped.tiles.end(), [](const navmesh::baked_tile& tile) { return !tile.data.empty(); });
    REQUIRE(walkable != swapped.tiles.end());
    const auto other = std::find_if(
        walkable + 1, swapped.tiles.end(), [](const navmesh::baked_tile& tile) { return !tile.data.empty(); });
    REQUIRE(other != swapped.tiles.end());
    std::swap(walkable->data, other->data);
    CHECK(refusal(navmesh::write_baked_mesh(swapped)).find("not Detour's tile") != std::string::npos);
}

TEST_CASE("navmesh data: a streamed world's coarse graph reads back as written, and a mesh without one is version 1")
{
    navmesh::baked_mesh baked = bake(floor_and_box(), small_tiles());
    const std::vector<std::byte> plain = navmesh::write_baked_mesh(baked);
    CHECK(plain[4] == std::byte{1});

    baked.graph.cells = {"west", "east"};
    baked.graph.regions = {{}, {0}, {1}, {0, 1}};
    baked.graph.portals = {navmesh::coarse_portal{.from = 1, .to = 2, .point = math::vec3{0.0f, 2.0f, 0.0f}},
                           navmesh::coarse_portal{.from = 1, .to = 2, .point = math::vec3{0.0f, -6.0f, 0.0f}},
                           navmesh::coarse_portal{.from = 0, .to = 1, .point = math::vec3{-9.5f, 0.0f, 0.0f}}};
    baked.graph.links = {navmesh::coarse_link{.from = 0, .to = 2, .region = 1, .cost = 9.75f},
                         navmesh::coarse_link{.from = 1, .to = 2, .region = 1, .cost = 11.5f},
                         navmesh::coarse_link{.from = 0, .to = 1, .region = 2, .cost = 8.0f}};
    const std::vector<std::byte> bytes = navmesh::write_baked_mesh(baked);
    CHECK(bytes[4] == std::byte{3});
    // The graph follows the tiles, which are written as they were.
    REQUIRE(bytes.size() > plain.size());
    CHECK(std::equal(plain.begin() + 8, plain.end(), bytes.begin() + 8));

    std::string error;
    const std::optional<navmesh::baked_mesh> read = navmesh::read_baked_mesh(bytes, error);
    REQUIRE_MESSAGE(read.has_value(), error);
    CHECK(read->graph.cells == baked.graph.cells);
    CHECK(read->graph.regions == baked.graph.regions);
    REQUIRE(read->graph.portals.size() == 3);
    CHECK(read->graph.portals[1].from == 1);
    CHECK(read->graph.portals[1].to == 2);
    CHECK(read->graph.portals[1].point.y == -6.0f);
    REQUIRE(read->graph.links.size() == 3);
    CHECK(read->graph.links[1].cost == 11.5f);
    CHECK(read->graph.links[2].region == 2);
    CHECK(navmesh::write_baked_mesh(*read) == bytes);

    // Version 2's links name no region: each is read with the lower region
    // its two portals both touch.
    std::vector<std::byte> older(bytes.begin(), bytes.end() - static_cast<std::ptrdiff_t>(3 * 16));
    for (const navmesh::coarse_link& link : baked.graph.links)
    {
        for (const std::uint32_t value : {link.from, link.to})
        {
            for (int k = 0; k < 4; ++k)
            {
                older.push_back(static_cast<std::byte>((value >> (8 * k)) & 0xffu));
            }
        }
        std::uint32_t bits = 0;
        std::memcpy(&bits, &link.cost, sizeof(bits));
        for (int k = 0; k < 4; ++k)
        {
            older.push_back(static_cast<std::byte>((bits >> (8 * k)) & 0xffu));
        }
    }
    older[4] = std::byte{2};
    const std::optional<navmesh::baked_mesh> old_read = navmesh::read_baked_mesh(older, error);
    REQUIRE_MESSAGE(old_read.has_value(), error);
    REQUIRE(old_read->graph.links.size() == 3);
    CHECK(old_read->graph.links[0].region == 1);
    CHECK(old_read->graph.links[2].region == 1);
    CHECK(old_read->graph.links[2].cost == 8.0f);

    // An index past what the graph holds, and a graph cut short, are refused.
    navmesh::baked_mesh broken = baked;
    broken.graph.links[0].to = 7;
    CHECK(refusal(navmesh::write_baked_mesh(broken)).find("portal it lacks") != std::string::npos);
    broken = baked;
    broken.graph.links[0].region = 2;
    CHECK(refusal(navmesh::write_baked_mesh(broken)).find("do not both touch") != std::string::npos);
    broken = baked;
    broken.graph.portals[0].to = 9;
    CHECK(refusal(navmesh::write_baked_mesh(broken)).find("region it lacks") != std::string::npos);
    std::vector<std::byte> cut = bytes;
    cut.resize(cut.size() - 3);
    CHECK(refusal(cut).find("cut short") != std::string::npos);
}

TEST_CASE("navmesh data: the cook ships a baked mesh under its GUID as it is, and refuses a file that is not one")
{
    tests::temporary_directory source;
    navmesh::baked_mesh baked = bake(floor_and_box(), small_tiles());
    baked.scene = "scenes/arena.scene.json";
    const std::vector<std::byte> bytes = navmesh::write_baked_mesh(baked);
    std::filesystem::create_directories(source.path() / "levels");
    REQUIRE(core::os::write_file(source.path() / "levels/arena.navmesh", bytes.data(), bytes.size()));
    source.write_file("levels/broken.navmesh", "not a mesh");
    source.write_file("scenes/arena.scene.json", R"({"format": "alphaengine.scene", "version": 3, "nodes": []})");
    tests::temporary_directory output;
    assets::cook_report report;
    {
        const tests::scoped_log_level quiet{core::logging::verbosity::fatal};
        report = assets::cook_content(source.path(), output.path());
    }
    CHECK(report.failed == std::vector<std::string>{"levels/broken.navmesh"});
    CHECK(report.navmeshes == 1);
    CHECK(report.copied == 1);

    assets::asset_database cooked{output.path()};
    {
        const tests::scoped_log_level quiet{core::logging::verbosity::error};
        cooked.scan();
    }
    const std::optional<std::string> file = cooked.cooked_path_of("levels/arena.navmesh");
    REQUIRE(file.has_value());
    CHECK(file->starts_with("cooked/"));
    CHECK(file->ends_with(".anav"));
    std::vector<std::byte> shipped;
    REQUIRE(core::os::read_file(output.path() / core::os::utf8_path(*file), shipped));
    CHECK(shipped == bytes);
    CHECK_FALSE(std::filesystem::exists(output.path() / "levels/arena.navmesh"));
}
