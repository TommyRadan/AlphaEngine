// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include <assets/scene_objects.hpp>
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
