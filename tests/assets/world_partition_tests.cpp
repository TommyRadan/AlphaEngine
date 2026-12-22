// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <set>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#include <nlohmann/json.hpp>

#include <assets/foliage.hpp>
#include <assets/foliage_layer.hpp>
#include <assets/hlod_build.hpp>
#include <assets/scatter.hpp>
#include <assets/scene_objects.hpp>
#include <assets/terrain.hpp>
#include <assets/world_layout.hpp>
#include <assets/world_partition.hpp>
#include <core/guid.hpp>
#include <core/math/dvec3.hpp>
#include <core/os/os.hpp>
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
    // Keeps a file from being replaced while it lives: read-only for Windows, in a directory that takes no new file
    // for the others.
    class write_protection
    {
    public:
        explicit write_protection(std::filesystem::path file) : m_file(std::move(file))
        {
            set(std::filesystem::perm_options::remove);
        }
        ~write_protection()
        {
            set(std::filesystem::perm_options::add);
        }
        write_protection(const write_protection&) = delete;
        write_protection& operator=(const write_protection&) = delete;

    private:
        void set(std::filesystem::perm_options change) const
        {
            constexpr std::filesystem::perms k_write = std::filesystem::perms::owner_write |
                                                       std::filesystem::perms::group_write |
                                                       std::filesystem::perms::others_write;
            std::error_code ignored;
            std::filesystem::permissions(m_file, k_write, change, ignored);
            std::filesystem::permissions(m_file.parent_path(), k_write, change, ignored);
        }

        std::filesystem::path m_file;
    };
} // namespace

TEST_CASE("world partition: a world file that cannot be written keeps every scene it names")
{
    tests::temporary_directory directory;
    directory.write_file("world/objects.scene.json",
                         R"({"format": "alphaengine.scene", "version": 4, "layout": "split"})");
    const assets::scene_object_source barrel = object(0, "barrel", {5.0, 5.0, 0.0}, "props");
    directory.write_file("world/objects.objects/" + barrel.name, barrel.text);
    directory.write_file("world/main.world.json", assets::to_json(two_grids()));
    std::string error;
    REQUIRE_MESSAGE(assets::partition_world_file(directory.path(), "world/main.world.json", {}, &error), error);
    const std::filesystem::path world = directory.path() / "world/main.world.json";
    const std::string before = tests::read_file(world);

    // The barrel moves to another cell, so the partition has no use for the scene of the one it was in.
    directory.write_file("world/objects.objects/" + barrel.name, object(0, "barrel", {15.0, 5.0, 0.0}, "props").text);
    {
        const write_protection protection{world};
        if (core::os::replace_file(world, before.data(), before.size()))
        {
            MESSAGE("not checked: this user may write everywhere");
            return;
        }
        CHECK_FALSE(assets::partition_world_file(directory.path(), "world/main.world.json", {}, &error));
        CHECK(error.find("cannot be written") != std::string::npos);
    }
    CHECK(tests::read_file(world) == before);
    CHECK(std::filesystem::exists(directory.path() / "world/main.cells/props_0_0.scene.json"));
    CHECK(std::filesystem::exists(directory.path() / "world/main.cells/props_0_0.objects" / barrel.name));

    // Once it can be, the old scene goes.
    REQUIRE_MESSAGE(assets::partition_world_file(directory.path(), "world/main.world.json", {}, &error), error);
    CHECK(tests::read_file(world).find("props_1_0") != std::string::npos);
    CHECK_FALSE(std::filesystem::exists(directory.path() / "world/main.cells/props_0_0.scene.json"));
    CHECK_FALSE(std::filesystem::exists(directory.path() / "world/main.cells/props_0_0.objects"));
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

    // The rest first, in the object's place and under its name and GUID: everything but the terrain, its
    // heightfield collider and the scatter over it.
    CHECK(cut->objects[0].name == object_guid(1) + ".object.json");
    const nlohmann::json rest = nlohmann::json::parse(cut->objects[0].text);
    CHECK(rest["guid"].get<std::string>() == object_guid(1));
    REQUIRE(rest["nodes"].size() == 2u);
    std::vector<std::string> kept;
    for (const nlohmann::json& component : rest["nodes"][0]["components"])
    {
        kept.push_back(component["type"].get<std::string>() + ":" + component["fields"].value("shape", std::string{}));
    }
    CHECK(kept == std::vector<std::string>{"world_object:", "collider:box"});

    // Each tile: the root alone, with its world object, terrain, heightfield collider and scatter.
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
        CHECK(types == std::vector<std::string>{"world_object:", "terrain:", "collider:heightfield", "scatter:"});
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

TEST_CASE("world partition: a streamed foliage layer's plants are split among its grid's cells, each plant once")
{
    // 30 plants from (-14.5, -9.5) up, a metre and a half apart, on a layer whose node stands at (100, 0, 1).
    std::vector<assets::foliage_instance> plants;
    for (int i = 0; i < 30; ++i)
    {
        plants.push_back(
            assets::foliage_instance{.position = core::math::vec3{-14.5f + 1.5f * static_cast<float>(i % 20),
                                                                  -9.5f + 6.0f * static_cast<float>(i / 20),
                                                                  0.25f * static_cast<float>(i)},
                                     .yaw = 0.1f * static_cast<float>(i),
                                     .scale = 1.0f,
                                     .type = static_cast<uint32_t>(i % 2)});
    }
    const std::vector<std::byte> plant_bytes = assets::encode_foliage(plants);
    const assets::hlod_file_loader load = [&plant_bytes](const std::string& path,
                                                         const std::string&) -> const std::vector<std::byte>*
    { return path == "foliage/grove.foliage" ? &plant_bytes : nullptr; };
    const std::string text = R"({"format": "alphaengine.scene.object", "version": 4, "guid": ")" + object_guid(1) +
                             R"(", "order": 1, "nodes": [{"id": 1, "name": "grove", "parent": null, "active": true,
            "transform": {"position": [100, 0, 1], "rotation": [1, 0, 0, 0], "scale": [1, 1, 1]},
            "components": [{"type": "world_object", "fields": {"grid": "props"}},
                           {"type": "foliage", "fields": {"layer": "foliage/grove.foliage.json",
                                                          "instances": "foliage/grove.foliage"}}]}]})";
    std::string error;
    const std::optional<assets::streamed_objects> streamed =
        assets::cut_streamed_objects(two_grids(),
                                     {assets::scene_object_source{object_guid(1) + ".object.json", text}},
                                     load,
                                     "cells/streamed",
                                     &error);
    REQUIRE_MESSAGE(streamed.has_value(), error);
    const std::vector<assets::scene_object_source>* cut = &streamed->objects;
    const std::vector<assets::world_partition_file>& files = streamed->files;
    REQUIRE(cut->size() == files.size());
    // Plants from x = 85.5 to 114, y = -9.5 and -3.5: cells 8 to 11 along X, -1 along Y.
    CHECK(cut->size() == 4u);

    // Every plant is in one cell's file once, moved into the space of its copy's node.
    std::vector<assets::foliage_instance> found;
    const std::optional<assets::world_partition> partition = assets::partition_world(two_grids(), *cut);
    REQUIRE(partition.has_value());
    for (std::size_t i = 0; i < cut->size(); ++i)
    {
        const nlohmann::json object = nlohmann::json::parse((*cut)[i].text);
        const nlohmann::json& root = object["nodes"][0];
        const double x = root["transform"]["position"][0].get<double>();
        const double y = root["transform"]["position"][1].get<double>();
        const double z = root["transform"]["position"][2].get<double>();
        CHECK(z == doctest::Approx(1.0));
        CHECK(root["components"][1]["fields"]["instances"].get<std::string>() == files[i].path);
        std::string reason;
        const std::optional<std::vector<assets::foliage_instance>> held =
            assets::decode_foliage(files[i].bytes, reason);
        REQUIRE(held.has_value());
        CHECK_FALSE(held->empty());
        for (assets::foliage_instance plant : *held)
        {
            // Within its cell, a 10 m square about the node.
            CHECK(std::abs(plant.position.x) <= 5.0f);
            CHECK(std::abs(plant.position.y) <= 5.0f);
            plant.position =
                plant.position +
                core::math::vec3{static_cast<float>(x - 100.0), static_cast<float>(y), static_cast<float>(z - 1.0)};
            found.push_back(plant);
        }
        // The partition puts the copy in the cell it is centred in.
        const std::string cell = "props_" + std::to_string(static_cast<int>(std::floor(x / 10.0))) + "_" +
                                 std::to_string(static_cast<int>(std::floor(y / 10.0)));
        CHECK(find_cell(*partition, cell) != nullptr);
    }
    REQUIRE(found.size() == plants.size());
    for (const assets::foliage_instance& plant : plants)
    {
        CAPTURE(plant.position.x);
        CHECK(std::count_if(found.begin(),
                            found.end(),
                            [&plant](const assets::foliage_instance& each)
                            {
                                return std::abs(each.position.x - plant.position.x) < 1e-4f &&
                                       std::abs(each.position.y - plant.position.y) < 1e-4f &&
                                       std::abs(each.position.z - plant.position.z) < 1e-4f &&
                                       each.type == plant.type && each.yaw == plant.yaw;
                            }) == 1);
    }
}

TEST_CASE("world partition: a terrain's foliage, scattered by its rules, goes with the terrain's tiles")
{
    assets::heightmap heights;
    heights.resolution = 9;
    heights.samples.assign(81, 16384);
    const std::vector<std::byte> height_bytes = assets::encode_heightmap(heights, "terrain/ground.r16");
    const std::string layer_text = R"({"format": "alphaengine.foliage_layer", "version": 1, "cell_size": 8,
        "types": [{"name": "grass", "levels": [{"mesh": "quad:1x1"}], "scatter": {"density": 0.5, "seed": 3}}]})";
    const std::vector<std::byte> layer_bytes{reinterpret_cast<const std::byte*>(layer_text.data()),
                                             reinterpret_cast<const std::byte*>(layer_text.data()) + layer_text.size()};
    const assets::hlod_file_loader load = [&](const std::string& path,
                                              const std::string&) -> const std::vector<std::byte>*
    {
        if (path == "terrain/ground.r16")
        {
            return &height_bytes;
        }
        return path == "foliage/grass.foliage.json" ? &layer_bytes : nullptr;
    };
    const std::string text = R"({"format": "alphaengine.scene.object", "version": 4, "guid": ")" + object_guid(1) +
                             R"(", "order": 1, "nodes": [{"id": 1, "name": "ground", "parent": null, "active": true,
            "transform": {"position": [10, 10, 0], "rotation": [1, 0, 0, 0], "scale": [1, 1, 1]},
            "components": [{"type": "world_object", "fields": {"grid": "props"}},
                           {"type": "terrain", "fields": {"heightmap": "terrain/ground.r16", "size": 20,
                                                          "height_scale": 8}},
                           {"type": "foliage", "fields": {"layer": "foliage/grass.foliage.json"}}]}]})";
    std::string error;
    const std::optional<assets::streamed_objects> streamed =
        assets::cut_streamed_objects(two_grids(),
                                     {assets::scene_object_source{object_guid(1) + ".object.json", text}},
                                     load,
                                     "cells/streamed",
                                     &error);
    REQUIRE_MESSAGE(streamed.has_value(), error);
    const std::vector<assets::scene_object_source>* cut = &streamed->objects;
    const std::vector<assets::world_partition_file>& files = streamed->files;
    REQUIRE(cut->size() == 4u);

    // The whole terrain's plants, as the component scatters them, against the tiles' plants put back.
    const std::optional<assets::foliage_layer> layer = assets::parse_foliage_layer(layer_text);
    REQUIRE(layer.has_value());
    const assets::terrain_heightfield whole{&heights, 20.0f, 8.0f};
    const std::vector<assets::foliage_instance> expected =
        assets::scatter_foliage(assets::terrain_foliage_surface(whole, nullptr),
                                layer->scatter_rules(),
                                assets::foliage_area{core::math::vec2{-10.0f, -10.0f}, core::math::vec2{10.0f, 10.0f}});
    REQUIRE_FALSE(expected.empty());
    std::size_t total = 0;
    for (const assets::world_partition_file& file : files)
    {
        if (!file.path.ends_with(".foliage"))
        {
            continue;
        }
        std::string reason;
        const std::optional<std::vector<assets::foliage_instance>> held = assets::decode_foliage(file.bytes, reason);
        REQUIRE(held.has_value());
        for (const assets::foliage_instance& plant : *held)
        {
            CHECK(std::abs(plant.position.x) <= 5.0f);
            CHECK(std::abs(plant.position.y) <= 5.0f);
        }
        total += held->size();
    }
    CHECK(total == expected.size());
    const nlohmann::json tile = nlohmann::json::parse((*cut)[0].text);
    CHECK(tile["nodes"][0]["components"][2]["fields"]["instances"].get<std::string>().ends_with(".foliage"));
}

namespace
{
    // A layer's plants, a few metres apart around its node, as a .foliage file.
    std::vector<std::byte> grove_plants(int count)
    {
        std::vector<assets::foliage_instance> plants;
        for (int i = 0; i < count; ++i)
        {
            plants.push_back(assets::foliage_instance{
                .position = core::math::vec3{-14.5f + 3.0f * static_cast<float>(i), 0.5f, 0.0f}, .scale = 1.0f});
        }
        return assets::encode_foliage(plants);
    }

    // A grove: a foliage layer on the root at (100, 0, 1), with @p extra components on the root and a lamp under it,
    // turned when @p rotation says so.
    std::string grove(const std::string& rotation = "[1, 0, 0, 0]",
                      const std::string& instances = "foliage/grove.foliage")
    {
        return R"({"format": "alphaengine.scene.object", "version": 4, "guid": ")" + object_guid(1) +
               R"(", "order": 1, "nodes": [{"id": 1, "name": "grove", "parent": null, "active": true,
            "transform": {"position": [100, 0, 1], "rotation": )" +
               rotation + R"(, "scale": [1, 1, 1]},
            "components": [{"type": "world_object", "fields": {"grid": "props"}},
                           {"type": "foliage", "fields": {"layer": "foliage/grove.foliage.json",
                                                          "instances": ")" +
               instances + R"("}},
                           {"type": "audio_source", "fields": {}}]},
            {"id": 2, "name": "lamp", "parent": 1, "active": true,
            "transform": {"position": [0, 0, 3], "rotation": [1, 0, 0, 0], "scale": [1, 1, 1]}}]})";
    }
} // namespace

TEST_CASE("world partition: a foliage layer's cells carry the layer alone, the rest of its object kept whole")
{
    const std::vector<std::byte> plants = grove_plants(10);
    const std::vector<std::byte> none = grove_plants(0);
    const assets::hlod_file_loader load = [&](const std::string& path,
                                              const std::string&) -> const std::vector<std::byte>*
    {
        if (path == "foliage/grove.foliage")
        {
            return &plants;
        }
        return path == "foliage/empty.foliage" ? &none : nullptr;
    };
    std::string error;
    const std::optional<assets::streamed_objects> cut = assets::cut_streamed_objects(
        two_grids(), {{object_guid(1) + ".object.json", grove()}}, load, "cells/streamed", &error);
    REQUIRE_MESSAGE(cut.has_value(), error);
    // The rest (its audio source and lamp, without the layer), then the layer's cells, from x = 85.5 to 112.5:
    // cells 8 to 11 along X.
    REQUIRE(cut->objects.size() == 5u);
    const nlohmann::json rest = nlohmann::json::parse(cut->objects[0].text);
    CHECK(rest["guid"].get<std::string>() == object_guid(1));
    CHECK(rest["nodes"].size() == 2u);
    REQUIRE(rest["nodes"][0]["components"].size() == 2u);
    CHECK(rest["nodes"][0]["components"][1]["type"].get<std::string>() == "audio_source");
    for (std::size_t index = 1; index < cut->objects.size(); ++index)
    {
        const nlohmann::json cell = nlohmann::json::parse(cut->objects[index].text);
        REQUIRE(cell["nodes"].size() == 1u);
        REQUIRE(cell["nodes"][0]["components"].size() == 2u);
        CHECK(cell["nodes"][0]["components"][1]["type"].get<std::string>() == "foliage");
    }

    // A layer with no plants, a turned one and one whose plants cannot be read stream whole, as they are.
    const tests::scoped_log_level quiet{core::logging::verbosity::fatal};
    for (const std::string& text : {grove("[1, 0, 0, 0]", "foliage/empty.foliage"),
                                    grove("[0.7071068, 0, 0, 0.7071068]"),
                                    grove("[1, 0, 0, 0]", "foliage/missing.foliage")})
    {
        const std::optional<assets::streamed_objects> whole = assets::cut_streamed_objects(
            two_grids(), {{object_guid(1) + ".object.json", text}}, load, "cells/streamed", &error);
        REQUIRE_MESSAGE(whole.has_value(), error);
        REQUIRE(whole->objects.size() == 1u);
        CHECK(whole->objects[0].text == text);
        CHECK(whole->files.empty());
        CHECK(assets::partition_world(two_grids(), whole->objects, {}, &error).has_value());
    }
}

TEST_CASE("world partition: a streamed terrain's scatters give each tile its share of the whole terrain's copies")
{
    // A hilly 20 m terrain centred on (10, 10), 8 m high.
    assets::heightmap heights;
    heights.resolution = 9;
    for (uint32_t i = 0; i < 81; ++i)
    {
        heights.samples.push_back(static_cast<uint16_t>(20000 + 3000 * ((i * 7) % 5)));
    }
    const std::vector<std::byte> height_bytes = assets::encode_heightmap(heights, "terrain/ground.r16");
    const assets::hlod_file_loader load = [&height_bytes](const std::string& path,
                                                          const std::string&) -> const std::vector<std::byte>*
    { return path == "terrain/ground.r16" ? &height_bytes : nullptr; };
    constexpr const char* rocks = R"({"spacing": 1.5, "jitter": 0.8, "density": 0.6, "seed": 7, "min_scale": 0.5})";
    constexpr const char* trees = R"({"spacing": 3, "jitter": 1, "seed": 2})";
    // Rocks on the root, and trees on a node of their own under it.
    const auto ground = [](const std::string& root_scatter, const std::string& child)
    {
        return R"({"format": "alphaengine.scene.object", "version": 4, "guid": ")" + object_guid(1) +
               R"(", "order": 1, "nodes": [{"id": 1, "name": "ground", "parent": null, "active": true,
            "transform": {"position": [10, 10, 0], "rotation": [1, 0, 0, 0], "scale": [1, 1, 1]},
            "components": [{"type": "world_object", "fields": {"grid": "props"}},
                           {"type": "terrain", "fields": {"heightmap": "terrain/ground.r16", "size": 20,
                                                          "height_scale": 8}},
                           {"type": "scatter", "fields": )" +
               root_scatter + R"(}]},
            {"id": 2, "name": "trees", "parent": 1, "active": true,
            "transform": {"position": [0, 0, 0], "rotation": [1, 0, 0, 0], "scale": [1, 1, 1]},
            "components": [)" +
               child + "]}]}";
    };
    const std::string text = ground(rocks, std::string{R"({"type": "scatter", "fields": )"} + trees + "}");
    std::string error;
    const std::optional<assets::streamed_objects> cut = assets::cut_streamed_objects(
        two_grids(), {{object_guid(1) + ".object.json", text}}, load, "cells/streamed", &error);
    REQUIRE_MESSAGE(cut.has_value(), error);
    // Four tiles, each with the root's scatter and the trees' node, and nothing left behind.
    REQUIRE(cut->objects.size() == 4u);

    // Each scatter's copies over the whole terrain, as the editor shows them.
    const assets::terrain_heightfield whole{&heights, 20.0f, 8.0f};
    const auto whole_copies = [&whole](const char* fields)
    {
        const nlohmann::json rule = nlohmann::json::parse(fields);
        assets::scatter_rule made;
        made.spacing = rule.value("spacing", made.spacing);
        made.jitter = rule.value("jitter", made.jitter);
        made.density = rule.value("density", made.density);
        made.min_scale = rule.value("min_scale", made.min_scale);
        made.seed = rule.value("seed", made.seed);
        return assets::scatter(assets::scatter_surface{.field = whole}, made);
    };
    for (const auto& [which, fields] : {std::pair{0, rocks}, std::pair{1, trees}})
    {
        CAPTURE(which);
        const std::vector<assets::scatter_placement> expected = whole_copies(fields);
        REQUIRE_FALSE(expected.empty());
        std::vector<assets::scatter_placement> found;
        for (const assets::scene_object_source& tile : cut->objects)
        {
            const nlohmann::json object = nlohmann::json::parse(tile.text);
            REQUIRE(object["nodes"].size() == 2u);
            const nlohmann::json& node = object["nodes"][static_cast<std::size_t>(which)];
            const nlohmann::json& component = node["components"].back();
            REQUIRE(component["type"].get<std::string>() == "scatter");
            const std::string baked = component["fields"]["baked"].get<std::string>();
            const auto file =
                std::find_if(cut->files.begin(),
                             cut->files.end(),
                             [&baked](const assets::world_partition_file& each) { return each.path == baked; });
            REQUIRE(file != cut->files.end());
            std::string reason;
            const std::optional<std::vector<assets::scatter_placement>> held =
                assets::decode_scatter_placements(file->bytes, reason);
            REQUIRE(held.has_value());
            // Back into the whole terrain's space from the tile's, whose root stands at its cell's centre.
            const nlohmann::json& position = object["nodes"][0]["transform"]["position"];
            for (assets::scatter_placement placement : *held)
            {
                CHECK(std::abs(placement.position.x) <= 5.0f);
                CHECK(std::abs(placement.position.y) <= 5.0f);
                placement.position.x += position[0].get<float>() - 10.0f;
                placement.position.y += position[1].get<float>() - 10.0f;
                found.push_back(placement);
            }
        }
        REQUIRE(found.size() == expected.size());
        for (const assets::scatter_placement& copy : expected)
        {
            CHECK(std::count_if(found.begin(),
                                found.end(),
                                [&copy](const assets::scatter_placement& each)
                                {
                                    return std::abs(each.position.x - copy.position.x) < 1e-4f &&
                                           std::abs(each.position.y - copy.position.y) < 1e-4f &&
                                           std::abs(each.position.z - copy.position.z) < 1e-4f &&
                                           each.yaw == copy.yaw && each.scale == copy.scale;
                                }) == 1);
        }
    }

    // Baked placements of the whole terrain, and a scatter on a node a tile cannot carry, are refused.
    CHECK_FALSE(assets::cut_streamed_objects(
                    two_grids(),
                    {{object_guid(1) + ".object.json", ground(R"({"baked": "scatter/rocks.scatter"})", "")}},
                    load,
                    "cells/streamed",
                    &error)
                    .has_value());
    CHECK(error.find("baked") != std::string::npos);
    CHECK_FALSE(assets::cut_streamed_objects(
                    two_grids(),
                    {{object_guid(1) + ".object.json",
                      ground("{}", R"({"type": "scatter", "fields": {}}, {"type": "audio_source", "fields": {}})")}},
                    load,
                    "cells/streamed",
                    &error)
                    .has_value());
    CHECK(error.find("trees") != std::string::npos);
    // A scatter whose fields are not an object is refused, not thrown on.
    for (const char* fields : {"[1, 2]", R"("rocks")"})
    {
        CAPTURE(fields);
        error.clear();
        CHECK_FALSE(
            assets::cut_streamed_objects(
                two_grids(), {{object_guid(1) + ".object.json", ground(fields, "")}}, load, "cells/streamed", &error)
                .has_value());
        CHECK(error.find("not an object") != std::string::npos);
    }

    // A scatter on a child with a terrain of its own scatters over that one, and stays with the rest of the object.
    const std::optional<assets::streamed_objects> own = assets::cut_streamed_objects(
        two_grids(),
        {{object_guid(1) + ".object.json",
          ground(rocks,
                 std::string{R"({"type": "terrain", "fields": {"heightmap": "terrain/ground.r16", "size": 4}},
                                {"type": "scatter", "fields": )"} +
                     trees + "}")}},
        load,
        "cells/streamed",
        &error);
    REQUIRE_MESSAGE(own.has_value(), error);
    std::size_t kept_whole = 0;
    for (const assets::scene_object_source& object : own->objects)
    {
        const nlohmann::json nodes = nlohmann::json::parse(object.text)["nodes"];
        for (const nlohmann::json& node : nodes)
        {
            if (node["name"].get<std::string>() != "trees")
            {
                continue;
            }
            ++kept_whole;
            CHECK_FALSE(node["components"].back()["fields"].contains("baked"));
        }
    }
    CHECK(kept_whole == 1u);

    // The tiles hold the copies the component draws under its cap over the whole terrain: on a grid wider than
    // one chunk, the first it places chunk by chunk, the chunks row by row, not the first row by row over the grid
    // or chunk by chunk column by column. The cap reaches past the first chunk's cells, so the order between chunks
    // counts as well.
    constexpr std::size_t dense_cap = 300;
    constexpr const char* dense = R"({"spacing": 0.5, "jitter": 0.8, "seed": 3, "max_instances": 300})";
    const nlohmann::json dense_rule = nlohmann::json::parse(dense);
    assets::scatter_rule dense_made;
    dense_made.spacing = dense_rule["spacing"].get<float>();
    dense_made.jitter = dense_rule["jitter"].get<float>();
    dense_made.seed = dense_rule["seed"].get<std::uint32_t>();
    const uint32_t dense_grid = assets::scatter_grid_size(dense_made, whole);
    REQUIRE(dense_grid > assets::scatter_chunk_cells);
    const std::vector<assets::scatter_placement> by_rows =
        assets::scatter(assets::scatter_surface{.field = whole}, dense_made);
    REQUIRE(dense_cap > static_cast<std::size_t>(assets::scatter_chunk_cells) * assets::scatter_chunk_cells);
    // The chunks walked row by row, as the component walks them, and column by column.
    const auto walk = [&](bool by_row)
    {
        std::vector<assets::scatter_placement> walked;
        for (uint32_t outer = 0; outer < dense_grid; outer += assets::scatter_chunk_cells)
        {
            for (uint32_t inner = 0; inner < dense_grid; inner += assets::scatter_chunk_cells)
            {
                const uint32_t x = by_row ? inner : outer;
                const uint32_t y = by_row ? outer : inner;
                assets::scatter_cells(assets::scatter_surface{.field = whole},
                                      dense_made,
                                      assets::scatter_cells_rect{x,
                                                                 y,
                                                                 std::min(x + assets::scatter_chunk_cells, dense_grid),
                                                                 std::min(y + assets::scatter_chunk_cells, dense_grid)},
                                      walked);
            }
        }
        return walked;
    };
    const std::vector<assets::scatter_placement> by_chunks = walk(true);
    const std::vector<assets::scatter_placement> by_columns = walk(false);
    CHECK(assets::scatter_by_chunks(assets::scatter_surface{.field = whole}, dense_made) == by_chunks);
    REQUIRE(by_chunks.size() > dense_cap);
    REQUIRE(by_rows.size() == by_chunks.size());
    REQUIRE(by_columns.size() == by_chunks.size());
    const auto first = [](const std::vector<assets::scatter_placement>& copies)
    {
        return std::vector<assets::scatter_placement>{copies.begin(),
                                                      copies.begin() + static_cast<std::ptrdiff_t>(dense_cap)};
    };
    const std::vector<assets::scatter_placement> drawn = first(by_chunks);
    const auto holds = [](const std::vector<assets::scatter_placement>& copies, const assets::scatter_placement& copy)
    {
        return std::count_if(copies.begin(),
                             copies.end(),
                             [&copy](const assets::scatter_placement& each)
                             {
                                 return std::abs(each.position.x - copy.position.x) < 1e-4f &&
                                        std::abs(each.position.y - copy.position.y) < 1e-4f && each.yaw == copy.yaw &&
                                        each.scale == copy.scale;
                             });
    };
    // The test tells the orders apart.
    for (const std::vector<assets::scatter_placement>& other : {first(by_rows), first(by_columns)})
    {
        CHECK(std::any_of(other.begin(),
                          other.end(),
                          [&](const assets::scatter_placement& copy) { return holds(drawn, copy) == 0; }));
    }
    const std::optional<assets::streamed_objects> capped = assets::cut_streamed_objects(
        two_grids(), {{object_guid(1) + ".object.json", ground(dense, "")}}, load, "cells/streamed", &error);
    REQUIRE_MESSAGE(capped.has_value(), error);
    std::vector<assets::scatter_placement> kept;
    std::size_t tiles = 0;
    std::size_t empty_tiles = 0;
    for (const assets::scene_object_source& tile : capped->objects)
    {
        const nlohmann::json object = nlohmann::json::parse(tile.text);
        // What the tiles leave of the object, its world_object and the trees' node with no scatter, carries none.
        const nlohmann::json& fields = object["nodes"][0]["components"].back()["fields"];
        if (!fields.contains("baked"))
        {
            CHECK(object["nodes"][0]["components"].size() == 1u);
            continue;
        }
        ++tiles;
        const std::string baked = fields["baked"].get<std::string>();
        const auto file =
            std::find_if(capped->files.begin(),
                         capped->files.end(),
                         [&baked](const assets::world_partition_file& each) { return each.path == baked; });
        REQUIRE(file != capped->files.end());
        std::string reason;
        const std::optional<std::vector<assets::scatter_placement>> held =
            assets::decode_scatter_placements(file->bytes, reason);
        REQUIRE(held.has_value());
        // A tile none of the kept copies stands on bakes an empty file.
        empty_tiles += held->empty() ? 1u : 0u;
        const nlohmann::json& position = object["nodes"][0]["transform"]["position"];
        for (assets::scatter_placement placement : *held)
        {
            placement.position.x += position[0].get<float>() - 10.0f;
            placement.position.y += position[1].get<float>() - 10.0f;
            kept.push_back(placement);
        }
    }
    CHECK(tiles == 4u);
    CHECK(empty_tiles >= 1u);
    REQUIRE(kept.size() == drawn.size());
    for (const assets::scatter_placement& copy : drawn)
    {
        CHECK(holds(kept, copy) == 1);
    }
}

TEST_CASE("world partition: each cell of a partitioned world holds the objects the partition put in it")
{
    tests::temporary_directory directory;
    directory.write_file("world/objects.scene.json",
                         R"({"format": "alphaengine.scene", "version": 4, "layout": "split"})");
    for (const assets::scene_object_source& each : {object(0, "barrel", {5.0, 5.0, 0.0}, "props"),
                                                    object(1, "tower", {150.0, 20.0, 0.0}, "buildings"),
                                                    object(2, "sky", {0.0, 0.0, 0.0}, "*"),
                                                    layered(3, "lamp", 6.0, "night")})
    {
        directory.write_file("world/objects.objects/" + each.name, each.text);
    }
    directory.write_file("world/main.world.json", assets::to_json(layered_world()));
    std::string error;
    REQUIRE_MESSAGE(assets::partition_world_file(directory.path(), "world/main.world.json", {}, &error), error);

    const std::optional<assets::world_object_cells> cells =
        assets::read_world_object_cells(directory.path(), "world/main.world.json", &error);
    REQUIRE_MESSAGE(cells.has_value(), error);
    const auto guid = [](int index) { return *core::guid::parse(object_guid(index)); };
    REQUIRE(cells->cells.size() == 2);
    // The lamp, of the night layer, is in its cell's part of that layer, and so in the cell.
    CHECK(cells->cells.at("props_0_0") == std::set<core::guid>{guid(0), guid(3)});
    CHECK(cells->cells.at("buildings_1_0") == std::set<core::guid>{guid(1)});
    CHECK(cells->persistent == std::set<core::guid>{guid(2)});

    CHECK_FALSE(assets::read_world_object_cells(directory.path(), "world/missing.world.json", &error).has_value());
    CHECK(error.find("missing") != std::string::npos);
}

TEST_CASE("world partition: a cell holding a streamed terrain's tile holds the terrain, a misnamed file its object")
{
    tests::temporary_directory directory;
    assets::heightmap heights;
    heights.resolution = 9;
    heights.samples.assign(81, 1000);
    const std::vector<std::byte> bytes = assets::encode_heightmap(heights, "terrain/ground.r16");
    directory.write_file("terrain/ground.r16", std::string{reinterpret_cast<const char*>(bytes.data()), bytes.size()});
    directory.write_file("world/objects.scene.json",
                         R"({"format": "alphaengine.scene", "version": 4, "layout": "split"})");
    // A 20 m terrain over the four cells around (10, 10), and a crate in one of them, its file named by no GUID.
    directory.write_file("world/objects.objects/" + object_guid(1) + ".object.json",
                         R"({"format": "alphaengine.scene.object", "version": 4, "guid": ")" + object_guid(1) +
                             R"(", "order": 1, "nodes": [{"id": 1, "name": "ground", "parent": null, "active": true,
            "transform": {"position": [10, 10, 0], "rotation": [1, 0, 0, 0], "scale": [1, 1, 1]},
            "components": [{"type": "world_object", "fields": {"grid": "props"}},
                           {"type": "terrain", "fields": {"size": 20, "heightmap": "terrain/ground.r16"}}]}]})");
    directory.write_file("world/objects.objects/crate.object.json", object(2, "crate", {5.0, 5.0, 0.0}, "props").text);
    directory.write_file("world/main.world.json", assets::to_json(two_grids()));
    std::string error;
    REQUIRE_MESSAGE(assets::partition_world_file(directory.path(), "world/main.world.json", {}, &error), error);

    const std::optional<assets::world_object_cells> cells =
        assets::read_world_object_cells(directory.path(), "world/main.world.json", &error);
    REQUIRE_MESSAGE(cells.has_value(), error);
    const core::guid terrain = *core::guid::parse(object_guid(1));
    const core::guid crate = *core::guid::parse(object_guid(2));
    REQUIRE(cells->cells.size() == 4);
    CHECK(cells->cells.at("props_0_0") == std::set<core::guid>{terrain, crate});
    for (const char* name : {"props_1_0", "props_0_1", "props_1_1"})
    {
        CHECK(cells->cells.at(name) == std::set<core::guid>{terrain});
    }
}
