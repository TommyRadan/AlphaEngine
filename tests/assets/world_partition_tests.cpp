// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include <assets/hlod_build.hpp>
#include <assets/scene_objects.hpp>
#include <assets/terrain.hpp>
#include <assets/world_layout.hpp>
#include <assets/world_partition.hpp>
#include <core/math/dvec3.hpp>
#include <tests/support/test_support.hpp>

namespace
{
    // The GUID of object @p index: 32 hex digits, its index last.
    std::string object_guid(int index)
    {
        const std::string text = std::to_string(index);
        return "abcdef" + std::string(26 - text.size(), '0') + text;
    }

    // The file of object @p index: one node named @p name at @p position, on @p grid ("" for none, "*" for
    // always loaded).
    assets::scene_object_source
    object(int index, const std::string& name, const core::math::dvec3& position, const std::string& grid = "")
    {
        std::string components;
        if (grid == "*")
        {
            components = R"(, "components": [{"type": "world_object", "fields": {"always_loaded": true}}])";
        }
        else if (!grid.empty())
        {
            components = R"(, "components": [{"type": "world_object", "fields": {"grid": ")" + grid + R"("}}])";
        }
        const std::string text =
            R"({"format": "alphaengine.scene.object", "version": 4, "guid": ")" + object_guid(index) +
            R"(", "order": )" + std::to_string(index) + R"(, "nodes": [{"id": 1, "name": ")" + name +
            R"(", "parent": null, "active": true, "transform": {"position": [)" + std::to_string(position.x) + ", " +
            std::to_string(position.y) + ", " + std::to_string(position.z) +
            R"(], "rotation": [1, 0, 0, 0], "scale": [1, 1, 1]})" + components + "}]}";
        return {object_guid(index) + ".object.json", text};
    }

    // A world of two grids: buildings in cells of 100 m, props in cells of 10 m.
    assets::world_layout two_grids()
    {
        assets::world_layout layout;
        layout.objects = "world/objects.scene.json";
        layout.grids = {{.name = "buildings", .cell_size = 100.0f, .loading_range = 300.0f},
                        {.name = "props", .cell_size = 10.0f, .loading_range = 30.0f}};
        return layout;
    }

    const assets::partitioned_cell* find_cell(const assets::world_partition& partition, const std::string& name)
    {
        for (const assets::partitioned_cell& cell : partition.cells)
        {
            if (cell.cell.name == name)
            {
                return &cell;
            }
        }
        return nullptr;
    }
} // namespace

TEST_CASE("world partition: objects land in the cells of their grids that hold their bounds' centres")
{
    const std::vector<assets::scene_object_source> objects = {
        object(0, "barrel", {5.0, 5.0, 0.0}, "props"),
        object(1, "crate", {15.0, -3.0, 1.0}, "props"),
        object(2, "tower", {150.0, 20.0, 0.0}, "buildings"),
        object(3, "sky", {0.0, 0.0, 0.0}, "*"),
        object(4, "hut", {-1.0, -1.0, 0.0}),
        object(5, "lamp", {7.0, 2.0, 0.0}, "props"),
    };
    std::string error;
    const std::optional<assets::world_partition> partition = assets::partition_world(two_grids(), objects, {}, &error);
    REQUIRE_MESSAGE(partition.has_value(), error);

    // The always-loaded object goes to the persistent level.
    CHECK(partition->persistent == std::vector<std::size_t>{3});

    // By grid in the world's order, then by row and column.
    REQUIRE(partition->cells.size() == 4);
    CHECK(partition->cells[0].cell.name == "buildings_-1_-1");
    CHECK(partition->cells[1].cell.name == "buildings_1_0");
    CHECK(partition->cells[2].cell.name == "props_1_-1");
    CHECK(partition->cells[3].cell.name == "props_0_0");

    const assets::partitioned_cell* props = find_cell(*partition, "props_0_0");
    REQUIRE(props != nullptr);
    CHECK(props->cell.grid == "props");
    CHECK(props->objects == std::vector<std::size_t>{0, 5});
    CHECK(props->cell.min.x == 0.0);
    CHECK(props->cell.max.x == 10.0);
    CHECK(props->cell.max.y == 10.0);

    // An object naming no grid streams on the first.
    const assets::partitioned_cell* hut = find_cell(*partition, "buildings_-1_-1");
    REQUIRE(hut != nullptr);
    CHECK(hut->objects == std::vector<std::size_t>{4});
    CHECK(hut->cell.min.x == -100.0);
    CHECK(hut->cell.max.x == 0.0);

    const assets::partitioned_cell* crate = find_cell(*partition, "props_1_-1");
    REQUIRE(crate != nullptr);
    CHECK(crate->objects == std::vector<std::size_t>{1});
    CHECK(crate->cell.min.z == 1.0);
}

TEST_CASE("world partition: an object's bounds place it by their centre and widen its cell's box")
{
    // The crate's root is at the origin, but what it draws spans x 12 to 20: its centre, 16, is in the second cell.
    const std::vector<assets::scene_object_source> objects = {object(0, "crate", {0.0, 0.0, 0.0}, "props")};
    const assets::world_object_bounds_fn bounds = [](std::string_view) -> std::optional<assets::world_object_bounds>
    { return assets::world_object_bounds{{12.0, 1.0, 0.0}, {20.0, 3.0, 6.0}}; };
    const std::optional<assets::world_partition> partition = assets::partition_world(two_grids(), objects, bounds);
    REQUIRE(partition.has_value());
    REQUIRE(partition->cells.size() == 1);
    const assets::world_cell& cell = partition->cells[0].cell;
    CHECK(cell.name == "props_1_0");
    CHECK(cell.min.x == 10.0);
    // Widened to hold the whole object, and as tall as it is wide from the object's lowest point.
    CHECK(cell.max.x == 20.0);
    CHECK(cell.min.z == 0.0);
    CHECK(cell.max.z == 10.0);
}

TEST_CASE("world partition: an object naming a grid the world has not, or a grid with no cell size, is refused")
{
    std::string error;
    CHECK_FALSE(assets::partition_world(two_grids(), {object(0, "crate", {0.0, 0.0, 0.0}, "rocks")}, {}, &error));
    CHECK(error.find("rocks") != std::string::npos);

    assets::world_layout sizeless = two_grids();
    sizeless.grids[1].cell_size = 0.0f;
    CHECK_FALSE(assets::partition_world(sizeless, {object(0, "crate", {0.0, 0.0, 0.0}, "props")}, {}, &error));
    CHECK(error.find("props") != std::string::npos);

    CHECK_FALSE(assets::partition_world(
        two_grids(), {assets::scene_object_source{object_guid(0) + ".object.json", "{}"}}, {}, &error));
}

TEST_CASE("world partition: a world file is partitioned into split cell scenes and written back with its cells")
{
    tests::temporary_directory directory;
    directory.write_file("world/objects.scene.json",
                         R"({"format": "alphaengine.scene", "version": 4, "layout": "split"})");
    const std::vector<assets::scene_object_source> objects = {
        object(0, "barrel", {5.0, 5.0, 0.0}, "props"),
        object(1, "tower", {150.0, 20.0, 0.0}, "buildings"),
        object(2, "sky", {0.0, 0.0, 0.0}, "*"),
    };
    for (const assets::scene_object_source& each : objects)
    {
        directory.write_file("world/objects.objects/" + each.name, each.text);
    }
    directory.write_file("world/main.world.json", assets::to_json(two_grids()));
    // A file of an earlier partition goes, but for the meta file of a scene it writes again, which keeps the
    // scene's GUID.
    directory.write_file("world/main.cells/stale.scene.json", "{}");
    directory.write_file("world/main.cells/stale.scene.json.meta", "{}");
    directory.write_file("world/main.cells/stale.objects/abcdef00000000000000000000000009.object.json", "{}");
    directory.write_file("world/main.cells/props_0_0.scene.json.meta", R"({"guid": "kept"})");

    std::string error;
    REQUIRE_MESSAGE(assets::partition_world_file(directory.path(), "world/main.world.json", {}, &error), error);

    CHECK(assets::world_cells_directory("world/main.world.json") == "world/main.cells");
    CHECK_FALSE(std::filesystem::exists(directory.path() / "world/main.cells/stale.scene.json"));
    CHECK_FALSE(std::filesystem::exists(directory.path() / "world/main.cells/stale.scene.json.meta"));
    CHECK_FALSE(std::filesystem::exists(directory.path() / "world/main.cells/stale.objects"));
    CHECK(tests::read_file(directory.path() / "world/main.cells/props_0_0.scene.json.meta") == R"({"guid": "kept"})");
    const std::string text = tests::read_file(directory.path() / "world/main.world.json");
    const std::optional<assets::world_layout> layout = assets::parse_world_layout(text, &error);
    REQUIRE_MESSAGE(layout.has_value(), error);
    CHECK(layout->objects == "world/objects.scene.json");
    CHECK(layout->persistent_level == "world/main.cells/persistent_level.scene.json");
    REQUIRE(layout->cells.size() == 2);
    CHECK(layout->cells[0].name == "buildings_1_0");
    CHECK(layout->cells[0].scene == "world/main.cells/buildings_1_0.scene.json");
    CHECK(layout->cells[1].grid == "props");

    // Each cell is a split scene holding copies of its objects' files, which join as the whole scene would.
    const std::optional<std::string> props =
        assets::read_scene_source(directory.path() / "world/main.cells/props_0_0.scene.json", &error);
    REQUIRE_MESSAGE(props.has_value(), error);
    CHECK(props->find("barrel") != std::string::npos);
    CHECK(props->find("tower") == std::string::npos);
    const std::optional<std::string> level =
        assets::read_scene_source(directory.path() / "world/main.cells/persistent_level.scene.json", &error);
    REQUIRE_MESSAGE(level.has_value(), error);
    CHECK(level->find("sky") != std::string::npos);

    // Partitioned again, it is written the same.
    REQUIRE(assets::partition_world_file(directory.path(), "world/main.world.json", {}, &error));
    CHECK(tests::read_file(directory.path() / "world/main.world.json") == text);
}

namespace
{
    // The file of object @p index on the props grid, of the data layers @p layers (comma-separated).
    assets::scene_object_source layered(int index, const std::string& name, double x, const std::string& layers)
    {
        assets::scene_object_source made = object(index, name, {x, 5.0, 0.0}, "props");
        const std::string grid = R"("grid": "props")";
        made.text.replace(made.text.find(grid), grid.size(), grid + R"(, "data_layers": ")" + layers + "\"");
        return made;
    }

    assets::world_layout layered_world()
    {
        assets::world_layout layout = two_grids();
        layout.data_layers = {{.name = "night"}, {.name = "quest"}, {.name = "blockout", .editor_only = true}};
        return layout;
    }
} // namespace

TEST_CASE("world partition: an object of data layers goes to its cell's part of that set, in the world's order")
{
    const std::vector<assets::scene_object_source> objects = {
        object(0, "barrel", {5.0, 5.0, 0.0}, "props"),
        layered(1, "lamp", 6.0, "night"),
        layered(2, "bridge", 7.0, " quest , night "),
        layered(3, "post", 15.0, "night"),
    };
    std::string error;
    const std::optional<assets::world_partition> partition =
        assets::partition_world(layered_world(), objects, {}, &error);
    REQUIRE_MESSAGE(partition.has_value(), error);
    const assets::partitioned_cell* first = find_cell(*partition, "props_0_0");
    REQUIRE(first != nullptr);
    CHECK(first->objects == std::vector<std::size_t>{0});
    REQUIRE(first->parts.size() == 2);
    CHECK(first->parts[0].layers == "night");
    CHECK(first->parts[0].objects == std::vector<std::size_t>{1});
    CHECK(first->parts[1].layers == "night+quest");
    CHECK(first->parts[1].objects == std::vector<std::size_t>{2});
    // A cell holding layered objects alone has no objects of its own.
    const assets::partitioned_cell* second = find_cell(*partition, "props_1_0");
    REQUIRE(second != nullptr);
    CHECK(second->objects.empty());
    REQUIRE(second->parts.size() == 1);

    CHECK_FALSE(assets::partition_world(layered_world(), {layered(0, "ghost", 1.0, "day")}, {}, &error).has_value());
    CHECK(error.find("day") != std::string::npos);
    assets::scene_object_source sky = object(0, "sky", {0.0, 0.0, 0.0}, "*");
    const std::string always = R"("always_loaded": true)";
    sky.text.replace(sky.text.find(always), always.size(), always + R"(, "data_layers": "night")");
    CHECK_FALSE(assets::partition_world(layered_world(), {sky}, {}, &error).has_value());
}

TEST_CASE("world partition: a world file's layered parts are written as scenes of their own beside their cells")
{
    tests::temporary_directory directory;
    directory.write_file("world/objects.scene.json",
                         R"({"format": "alphaengine.scene", "version": 4, "layout": "split"})");
    for (const assets::scene_object_source& each : {layered(0, "lamp", 6.0, "night"),
                                                    layered(1, "post", 15.0, "night"),
                                                    object(2, "barrel", {15.0, 5.0, 0.0}, "props")})
    {
        directory.write_file("world/objects.objects/" + each.name, each.text);
    }
    directory.write_file("world/main.world.json", assets::to_json(layered_world()));
    std::string error;
    REQUIRE_MESSAGE(assets::partition_world_file(directory.path(), "world/main.world.json", {}, &error), error);

    const std::optional<assets::world_layout> layout =
        assets::parse_world_layout(tests::read_file(directory.path() / "world/main.world.json"), &error);
    REQUIRE_MESSAGE(layout.has_value(), error);
    REQUIRE(layout->cells.size() == 2);
    CHECK(layout->cells[0].name == "props_0_0");
    CHECK(layout->cells[0].scene.empty());
    REQUIRE(layout->cells[0].parts.size() == 1);
    CHECK(layout->cells[0].parts[0].scene == "world/main.cells/props_0_0__night.scene.json");
    CHECK(layout->cells[1].scene == "world/main.cells/props_1_0.scene.json");
    CHECK(layout->cells[1].parts[0].scene == "world/main.cells/props_1_0__night.scene.json");
    const std::optional<std::string> lamp =
        assets::read_scene_source(directory.path() / "world/main.cells/props_0_0__night.scene.json", &error);
    REQUIRE_MESSAGE(lamp.has_value(), error);
    CHECK(lamp->find("lamp") != std::string::npos);
    CHECK_FALSE(std::filesystem::exists(directory.path() / "world/main.cells/props_0_0.scene.json"));
}

TEST_CASE("world partition: a streamed terrain is cut into a tile per cell, each landing in its own")
{
    assets::heightmap heights;
    heights.resolution = 9;
    for (uint32_t i = 0; i < 81; ++i)
    {
        heights.samples.push_back(static_cast<uint16_t>(i * 100));
    }
    const std::vector<std::byte> height_bytes = assets::encode_heightmap(heights, "terrain/ground.r16");
    const assets::hlod_file_loader load = [&height_bytes](const std::string& path,
                                                          const std::string&) -> const std::vector<std::byte>*
    { return path == "terrain/ground.r16" ? &height_bytes : nullptr; };

    // A 20 m terrain centred on (10, 10) on the 10 m props grid, beside a crate.
    const std::string terrain_text =
        R"({"format": "alphaengine.scene.object", "version": 4, "guid": ")" + object_guid(1) +
        R"(", "order": 1, "nodes": [{"id": 1, "name": "ground", "parent": null, "active": true,
            "transform": {"position": [10, 10, 2], "rotation": [1, 0, 0, 0], "scale": [1, 1, 1]},
            "components": [{"type": "world_object", "fields": {"grid": "props"}},
                           {"type": "terrain", "fields": {"heightmap": "terrain/ground.r16", "size": 20,
                                                          "height_scale": 8}}]}]})";
    const std::vector<assets::scene_object_source> objects{
        object(0, "crate", core::math::dvec3{105.0, 5.0, 0.0}, "props"),
        assets::scene_object_source{object_guid(1) + ".object.json", terrain_text}};
    std::string error;
    const std::optional<assets::streamed_objects> cut =
        assets::cut_streamed_objects(two_grids(), objects, load, "world/objects.cells/streamed", &error);
    REQUIRE_MESSAGE(cut.has_value(), error);
    const std::vector<assets::scene_object_source>* tiled = &cut->objects;
    const std::vector<assets::world_partition_file>& files = cut->files;
    // The terrain-only object leaves nothing of its own beside its tiles.
    REQUIRE(tiled->size() == 5u);
    CHECK((*tiled)[0].text == objects[0].text);
    REQUIRE(files.size() == 4u);
    for (const assets::world_partition_file& file : files)
    {
        CHECK(file.path.starts_with("world/objects.cells/streamed/"));
        CHECK(file.path.ends_with(".heightmap.r16"));
    }
    // Each tile is a 10 m terrain on its padded heightmap file, placed at its cell's centre.
    const nlohmann::json tile = nlohmann::json::parse((*tiled)[1].text);
    const nlohmann::json& root = tile["nodes"][0];
    CHECK(root["transform"]["position"][0].get<double>() == doctest::Approx(5.0));
    CHECK(root["transform"]["position"][1].get<double>() == doctest::Approx(5.0));
    CHECK(root["transform"]["position"][2].get<double>() == doctest::Approx(2.0));
    const nlohmann::json& fields = root["components"][1]["fields"];
    CHECK(fields["size"].get<double>() == doctest::Approx(10.0));
    CHECK(fields["apron"].get<bool>());
    CHECK(fields["joined_edges"].get<int>() == (assets::terrain_edge::east | assets::terrain_edge::north));
    CHECK(fields["source_size"].get<double>() == doctest::Approx(20.0));
    CHECK(fields["heightmap"].get<std::string>() == files[0].path);
    CHECK(tile["guid"].get<std::string>() != object_guid(1));
    std::string reason;
    const std::optional<assets::heightmap> padded = assets::decode_heightmap(files[0].bytes, files[0].path, reason);
    REQUIRE(padded.has_value());
    CHECK(padded->resolution == 7u);

    // Each tile's box is its square, from its lowest sample to its highest: the heights rise along the rows and
    // columns from 0 to 8000 of 65535 over the 8 m height scale.
    const std::string tile_guid = tile["guid"].get<std::string>();
    REQUIRE(cut->bounds.count(tile_guid) == 1u);
    const assets::world_object_bounds& box = cut->bounds.at(tile_guid);
    CHECK(box.min.x == doctest::Approx(0.0));
    CHECK(box.max.x == doctest::Approx(10.0));
    CHECK(box.min.y == doctest::Approx(0.0));
    CHECK(box.max.y == doctest::Approx(10.0));
    CHECK(box.max.z > box.min.z);
    CHECK(box.min.z >= 2.0);
    CHECK(box.max.z <= 2.0 + 8.0 * 8000.0 / 65535.0 + 1e-6);

    const std::optional<assets::world_partition> partition =
        assets::partition_world(two_grids(), *tiled, assets::streamed_object_bounds(cut->bounds, {}));
    REQUIRE(partition.has_value());
    for (const char* name : {"props_0_0", "props_1_0", "props_0_1", "props_1_1", "props_10_0"})
    {
        CAPTURE(name);
        const assets::partitioned_cell* cell = find_cell(*partition, name);
        REQUIRE(cell != nullptr);
        CHECK(cell->objects.size() == 1u);
    }

    // A terrain off its grid's cells is refused, naming why.
    std::string moved = terrain_text;
    moved.replace(moved.find("[10, 10, 2]"), 11, "[13, 10, 2]");
    CHECK_FALSE(assets::cut_streamed_objects(two_grids(),
                                             {assets::scene_object_source{object_guid(1) + ".object.json", moved}},
                                             load,
                                             "world/objects.cells/streamed",
                                             &error)
                    .has_value());
    CHECK(error.find("corner") != std::string::npos);
    // A position that is not three numbers, and a GUID that is not a string, are refused rather than thrown on.
    std::string bad_position = terrain_text;
    bad_position.replace(bad_position.find("[10, 10, 2]"), 11, R"(["10", 10, 2])");
    CHECK_FALSE(
        assets::cut_streamed_objects(two_grids(),
                                     {assets::scene_object_source{object_guid(1) + ".object.json", bad_position}},
                                     load,
                                     "world/objects.cells/streamed",
                                     &error)
            .has_value());
    CHECK(error.find("three numbers") != std::string::npos);
    std::string bad_guid = terrain_text;
    bad_guid.replace(bad_guid.find("\"" + object_guid(1) + "\""), object_guid(1).size() + 2, "7");
    CHECK_FALSE(assets::cut_streamed_objects(two_grids(),
                                             {assets::scene_object_source{object_guid(1) + ".object.json", bad_guid}},
                                             load,
                                             "world/objects.cells/streamed",
                                             &error)
                    .has_value());
    CHECK(error.find("GUID") != std::string::npos);
}

TEST_CASE("world partition: a streamed terrain's tiles carry its terrain alone, the rest of its object kept whole")
{
    assets::heightmap heights;
    heights.resolution = 9;
    heights.samples.assign(81, 1000);
    const std::vector<std::byte> height_bytes = assets::encode_heightmap(heights, "terrain/ground.r16");
    const assets::hlod_file_loader load = [&height_bytes](const std::string& path,
                                                          const std::string&) -> const std::vector<std::byte>*
    { return path == "terrain/ground.r16" ? &height_bytes : nullptr; };
    // A terrain with its heightfield collider, a scatter of rocks and a box collider on its root, and a tower under
    // it.
    const std::string text = R"({"format": "alphaengine.scene.object", "version": 4, "guid": ")" + object_guid(1) +
                             R"(", "order": 1, "nodes": [{"id": 1, "name": "ground", "parent": null, "active": true,
            "transform": {"position": [10, 10, 0], "rotation": [1, 0, 0, 0], "scale": [1, 1, 1]},
            "components": [{"type": "world_object", "fields": {"grid": "props"}},
                           {"type": "terrain", "fields": {"heightmap": "terrain/ground.r16", "size": 20}},
                           {"type": "collider", "fields": {"shape": "heightfield"}},
                           {"type": "collider", "fields": {"shape": "box"}},
                           {"type": "scatter", "fields": {}}]},
            {"id": 2, "name": "tower", "parent": 1, "active": true,
            "transform": {"position": [1, 1, 0], "rotation": [1, 0, 0, 0], "scale": [1, 1, 1]}}]})";
    std::string error;
    const std::optional<assets::streamed_objects> cut =
        assets::cut_streamed_objects(two_grids(),
                                     {assets::scene_object_source{object_guid(1) + ".object.json", text}},
                                     load,
                                     "world/objects.cells/streamed",
                                     &error);
    REQUIRE_MESSAGE(cut.has_value(), error);
    REQUIRE(cut->objects.size() == 5u);

    // The rest first, in the object's place and under its name and GUID: everything but the terrain and its
    // heightfield collider.
    CHECK(cut->objects[0].name == object_guid(1) + ".object.json");
    const nlohmann::json rest = nlohmann::json::parse(cut->objects[0].text);
    CHECK(rest["guid"].get<std::string>() == object_guid(1));
    REQUIRE(rest["nodes"].size() == 2u);
    std::vector<std::string> kept;
    for (const nlohmann::json& component : rest["nodes"][0]["components"])
    {
        kept.push_back(component["type"].get<std::string>() + ":" + component["fields"].value("shape", std::string{}));
    }
    CHECK(kept == std::vector<std::string>{"world_object:", "collider:box", "scatter:"});

    // Each tile: the root alone, with its world object, terrain and heightfield collider.
    for (std::size_t index = 1; index < cut->objects.size(); ++index)
    {
        CAPTURE(index);
        const nlohmann::json tile = nlohmann::json::parse(cut->objects[index].text);
        REQUIRE(tile["nodes"].size() == 1u);
        std::vector<std::string> types;
        for (const nlohmann::json& component : tile["nodes"][0]["components"])
        {
            types.push_back(component["type"].get<std::string>() + ":" +
                            component["fields"].value("shape", std::string{}));
        }
        CHECK(types == std::vector<std::string>{"world_object:", "terrain:", "collider:heightfield"});
    }

    // The partition puts the rest in the cell of its root, the tower beside it, and each tile in its own.
    const std::optional<assets::world_partition> partition =
        assets::partition_world(two_grids(), cut->objects, assets::streamed_object_bounds(cut->bounds, {}), &error);
    REQUIRE_MESSAGE(partition.has_value(), error);
    const assets::partitioned_cell* middle = find_cell(*partition, "props_1_1");
    REQUIRE(middle != nullptr);
    CHECK(middle->objects.size() == 2u);
}

TEST_CASE("world partition: an editor's partition finds a streamed terrain's heightmap by its GUID once it moved")
{
    tests::temporary_directory directory;
    // The heightmap lives at terrain/moved.r16 now, its meta keeping its GUID; the object still names the old path.
    assets::heightmap heights;
    heights.resolution = 9;
    heights.samples.assign(81, 1000);
    const std::vector<std::byte> bytes = assets::encode_heightmap(heights, "terrain/moved.r16");
    directory.write_file("terrain/moved.r16", std::string{reinterpret_cast<const char*>(bytes.data()), bytes.size()});
    directory.write_file("terrain/moved.r16.meta",
                         R"({"guid": "fedcba98765432100123456789abcdef", "importer": "heightmap"})");
    directory.write_file("world/objects.scene.json",
                         R"({"format": "alphaengine.scene", "version": 4, "layout": "split"})");
    directory.write_file("world/objects.objects/" + object_guid(1) + ".object.json",
                         R"({"format": "alphaengine.scene.object", "version": 4, "guid": ")" + object_guid(1) +
                             R"(", "order": 1, "nodes": [{"id": 1, "name": "ground", "parent": null, "active": true,
            "transform": {"position": [10, 10, 0], "rotation": [1, 0, 0, 0], "scale": [1, 1, 1]},
            "components": [{"type": "world_object", "fields": {"grid": "props"}},
                           {"type": "terrain", "fields": {"size": 20, "heightmap":
                               {"path": "terrain/old.r16", "guid": "fedcba98765432100123456789abcdef"}}}]}]})");
    directory.write_file("world/main.world.json", assets::to_json(two_grids()));

    std::string error;
    REQUIRE_MESSAGE(assets::partition_world_file(directory.path(), "world/main.world.json", {}, &error), error);
    std::size_t tiles = 0;
    for (const auto& entry : std::filesystem::directory_iterator(directory.path() / "world/main.cells/streamed"))
    {
        tiles += entry.path().string().ends_with(".heightmap.r16") ? 1u : 0u;
    }
    CHECK(tiles == 4u);
}
