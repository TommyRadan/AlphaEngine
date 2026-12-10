// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <optional>
#include <string>
#include <vector>

#include <assets/world_layout.hpp>
#include <core/math/dvec3.hpp>

namespace
{
    constexpr const char* k_world = R"({
    "format": "alphaengine.world",
    "version": 1,
    "persistent_level": "scenes/world.scene.json",
    "cell_size": 32,
    "streaming": { "unload_margin": 4, "max_loaded_cells": 6, "budget_ms": 1.5, "hlod_distance": 200, "max_loaded_hlods": 9 },
    "cells": [
        { "name": "0_0", "scene": "scenes/cell_0_0.scene.json", "bounds": { "min": [0, 0, 0], "max": [32, 32, 8] } },
        { "name": "1_0", "scene": "0123456789abcdef0123456789abcdef", "bounds": { "min": [32, 0, 0], "max": [64, 32, 8] },
          "hlod": "worlds/main.hlod/1_0.scene.json" }
    ]
})";

    // The error the text @p text is refused with; empty when it parses.
    std::string refusal(const std::string& text)
    {
        std::string error;
        const std::optional<assets::world_layout> layout = assets::parse_world_layout(text, &error);
        return layout ? std::string{} : error;
    }
} // namespace

TEST_CASE("world layout: a world file gives its persistent level, cell size, streaming settings and cells")
{
    std::string error;
    const std::optional<assets::world_layout> layout = assets::parse_world_layout(k_world, &error);
    REQUIRE_MESSAGE(layout.has_value(), error);
    CHECK(layout->persistent_level == "scenes/world.scene.json");
    CHECK(layout->cell_size == doctest::Approx(32.0f));
    CHECK(layout->streaming.unload_margin == doctest::Approx(4.0f));
    CHECK(layout->streaming.max_loaded_cells == 6);
    CHECK(layout->streaming.budget_ms == doctest::Approx(1.5f));
    REQUIRE(layout->cells.size() == 2);
    CHECK(layout->cells[0].name == "0_0");
    CHECK(layout->cells[0].scene == "scenes/cell_0_0.scene.json");
    CHECK(layout->cells[1].scene == "0123456789abcdef0123456789abcdef");
    CHECK(layout->cells[1].min.x == doctest::Approx(32.0f));
    CHECK(layout->cells[1].max.z == doctest::Approx(8.0f));
    CHECK(layout->streaming.hlod_distance == doctest::Approx(200.0f));
    CHECK(layout->streaming.max_loaded_hlods == 9);
    CHECK(layout->cells[0].hlod.empty());
    CHECK(layout->cells[1].hlod == "worlds/main.hlod/1_0.scene.json");
}

TEST_CASE("world layout: what a file leaves out takes the defaults")
{
    const std::optional<assets::world_layout> layout =
        assets::parse_world_layout(R"({"format": "alphaengine.world", "version": 1, "cells": []})");
    REQUIRE(layout.has_value());
    const assets::world_streaming_settings defaults;
    CHECK(layout->persistent_level.empty());
    CHECK(layout->cell_size == 0.0f);
    CHECK(layout->streaming.unload_margin == defaults.unload_margin);
    CHECK(layout->streaming.max_loaded_cells == defaults.max_loaded_cells);
    CHECK(layout->streaming.budget_ms == defaults.budget_ms);
    CHECK(layout->streaming.hlod_distance == 0.0f);
    CHECK(layout->streaming.max_loaded_hlods == defaults.max_loaded_hlods);
    CHECK(layout->cells.empty());
}

TEST_CASE("world layout: a layout written as a file reads back the same")
{
    const std::optional<assets::world_layout> layout = assets::parse_world_layout(k_world);
    REQUIRE(layout.has_value());
    const std::string text = assets::to_json(*layout);
    CHECK(text.back() == '\n');
    const std::optional<assets::world_layout> again = assets::parse_world_layout(text);
    REQUIRE(again.has_value());
    CHECK(assets::to_json(*again) == text);
    CHECK(again->persistent_level == layout->persistent_level);
    REQUIRE(again->cells.size() == layout->cells.size());
    CHECK(again->cells[1].name == layout->cells[1].name);
    CHECK(again->cells[1].max.x == layout->cells[1].max.x);
    CHECK(again->cells[1].hlod == layout->cells[1].hlod);
    CHECK(again->streaming.hlod_distance == layout->streaming.hlod_distance);
    CHECK(again->streaming.max_loaded_hlods == layout->streaming.max_loaded_hlods);
}

TEST_CASE(
    "world layout: a file that is not a world of a version this build reads, or whose cells are wrong, is refused")
{
    CHECK_FALSE(refusal("not json").empty());
    CHECK_FALSE(refusal(R"({"format": "alphaengine.scene", "version": 1, "cells": []})").empty());
    CHECK_FALSE(refusal(R"({"format": "alphaengine.world", "version": 3, "cells": []})").empty());
    CHECK_FALSE(refusal(R"({"format": "alphaengine.world", "version": 1})").empty());
    CHECK_FALSE(
        refusal(R"({"format": "alphaengine.world", "version": 1, "streaming": {"max_loaded_cells": 0}, "cells": []})")
            .empty());
    CHECK_FALSE(refusal(R"({"format": "alphaengine.world", "version": 1, "streaming": {"budget_ms": -1}, "cells": []})")
                    .empty());
    CHECK_FALSE(
        refusal(R"({"format": "alphaengine.world", "version": 1, "streaming": {"hlod_distance": -1}, "cells": []})")
            .empty());
    CHECK_FALSE(
        refusal(R"({"format": "alphaengine.world", "version": 1, "streaming": {"max_loaded_hlods": 0}, "cells": []})")
            .empty());
    CHECK_FALSE(refusal(R"({"format": "alphaengine.world", "version": 1, "cells": [
        {"name": "a", "scene": "a.scene.json", "bounds": {"min": [0, 0, 0], "max": [1, 1, 1]}, "hlod": 3}]})")
                    .empty());
    CHECK_FALSE(refusal(R"({"format": "alphaengine.world", "version": 1, "cells": [
        {"name": "a", "bounds": {"min": [0, 0, 0], "max": [1, 1, 1]}}]})")
                    .empty());
    CHECK(refusal(R"({"format": "alphaengine.world", "version": 1, "cells": [
        {"name": "a", "scene": "a.scene.json", "bounds": {"min": [0, 0, 0], "max": [1, 1, 1]}},
        {"name": "a", "scene": "b.scene.json", "bounds": {"min": [0, 0, 0], "max": [1, 1, 1]}}]})")
              .find("used twice") != std::string::npos);
    for (const char* name : {"a/b", "..", "c:d", "e\\\\f"})
    {
        CAPTURE(name);
        CHECK_FALSE(refusal(std::string{R"({"format": "alphaengine.world", "version": 1, "cells": [{"name": ")"} +
                            name + R"(", "scene": "a.scene.json", "bounds": {"min": [0, 0, 0], "max": [1, 1, 1]}}]})")
                        .empty());
    }
    CHECK_FALSE(
        refusal(
            R"({"format": "alphaengine.world", "version": 1, "streaming": {"max_loaded_cells": 1e12}, "cells": []})")
            .empty());
    CHECK_FALSE(refusal(R"({"format": "alphaengine.world", "version": 1, "cells": [
        {"name": "a", "scene": "a.scene.json", "bounds": {"min": [2, 0, 0], "max": [1, 1, 1]}}]})")
                    .empty());
    CHECK_FALSE(refusal(R"({"format": "alphaengine.world", "version": 1, "cells": [
        {"name": "a", "scene": "a.scene.json", "bounds": {"min": [0, 0], "max": [1, 1, 1]}}]})")
                    .empty());
}

TEST_CASE("world layout: a world of version 2 gives its grids, and each cell the grid it names")
{
    std::string error;
    const std::optional<assets::world_layout> layout = assets::parse_world_layout(R"({
    "format": "alphaengine.world",
    "version": 2,
    "streaming": { "max_loaded_cells": 12, "budget_ms": 3 },
    "grids": [
        { "name": "buildings", "cell_size": 128, "loading_range": 384, "max_loaded_cells": 4, "budget_ms": 1 },
        { "name": "props", "cell_size": 32, "loading_range": 64 }
    ],
    "cells": [
        { "name": "b", "grid": "buildings", "scene": "b.scene.json", "bounds": { "min": [0, 0, 0], "max": [128, 128, 32] } },
        { "name": "p", "grid": "props", "scene": "p.scene.json", "bounds": { "min": [0, 0, 0], "max": [32, 32, 8] } },
        { "name": "d", "scene": "d.scene.json", "bounds": { "min": [0, 0, 0], "max": [32, 32, 8] } }
    ]
})",
                                                                                  &error);
    REQUIRE_MESSAGE(layout.has_value(), error);
    REQUIRE(layout->grids.size() == 2);
    CHECK(layout->grids[0].name == "buildings");
    CHECK(layout->grids[0].loading_range == doctest::Approx(384.0f));
    CHECK(layout->grids[1].max_loaded_cells == 0);
    CHECK(layout->cell_size == doctest::Approx(128.0f));

    // The grids with the world's limit and budget filled in, and each cell's grid.
    const std::vector<assets::world_grid> grids = assets::resolved_grids(*layout);
    REQUIRE(grids.size() == 2);
    CHECK(grids[0].max_loaded_cells == 4);
    CHECK(grids[0].budget_ms == doctest::Approx(1.0f));
    CHECK(grids[1].max_loaded_cells == 12);
    CHECK(grids[1].budget_ms == doctest::Approx(3.0f));
    CHECK(assets::grid_index(grids, layout->cells[0]) == 0);
    CHECK(assets::grid_index(grids, layout->cells[1]) == 1);
    // A cell naming no grid streams on the first.
    CHECK(assets::grid_index(grids, layout->cells[2]) == 0);

    // It writes back the same.
    const std::optional<assets::world_layout> again = assets::parse_world_layout(assets::to_json(*layout), &error);
    REQUIRE_MESSAGE(again.has_value(), error);
    CHECK(assets::to_json(*again) == assets::to_json(*layout));
    REQUIRE(again->grids.size() == 2);
    CHECK(again->grids[1].name == "props");
    CHECK(again->cells[1].grid == "props");
}

TEST_CASE("world layout: a world of version 1 streams on one grid, main, of its own settings")
{
    const std::optional<assets::world_layout> layout = assets::parse_world_layout(k_world);
    REQUIRE(layout.has_value());
    CHECK(layout->grids.empty());
    const std::vector<assets::world_grid> grids = assets::resolved_grids(*layout);
    REQUIRE(grids.size() == 1);
    CHECK(grids[0].name == assets::k_main_grid);
    CHECK(grids[0].cell_size == doctest::Approx(32.0f));
    CHECK(grids[0].loading_range == 0.0f);
    CHECK(grids[0].max_loaded_cells == 6);
    CHECK(grids[0].budget_ms == doctest::Approx(1.5f));
    CHECK(assets::grid_index(grids, layout->cells[1]) == 0);

    // Written again, it is a world of version 2 with that grid, which reads back the same.
    const std::string text = assets::to_json(*layout);
    CHECK(text.find("\"version\": 2") != std::string::npos);
    const std::optional<assets::world_layout> again = assets::parse_world_layout(text);
    REQUIRE(again.has_value());
    const std::vector<assets::world_grid> same = assets::resolved_grids(*again);
    REQUIRE(same.size() == 1);
    CHECK(same[0].name == assets::k_main_grid);
    CHECK(same[0].cell_size == doctest::Approx(32.0f));
    CHECK(same[0].max_loaded_cells == 6);
}

TEST_CASE("world layout: grids that are wrong, or a cell naming a grid there is not, are refused")
{
    const auto world = [](const std::string& version, const std::string& grids, const std::string& cell_grid)
    {
        return R"({"format": "alphaengine.world", "version": )" + version +
               (grids.empty() ? "" : ", \"grids\": " + grids) + R"(, "cells": [{"name": "a", )" + cell_grid +
               R"("scene": "a.scene.json", "bounds": {"min": [0, 0, 0], "max": [1, 1, 1]}}]})";
    };
    CHECK(refusal(world("2", R"([{"name": "g"}])", R"("grid": "g", )")).empty());
    CHECK_FALSE(refusal(world("2", R"([{"name": "g"}])", R"("grid": "h", )")).empty());
    CHECK_FALSE(refusal(world("2", R"([{"name": "g"}, {"name": "g"}])", "")).empty());
    CHECK_FALSE(refusal(world("2", R"([{"cell_size": 4}])", "")).empty());
    CHECK_FALSE(refusal(world("2", R"([{"name": "g", "loading_range": -1}])", "")).empty());
    CHECK_FALSE(refusal(world("2", R"([{"name": "g", "budget_ms": -1}])", "")).empty());
    CHECK_FALSE(refusal(world("2", "[]", "")).empty());
    // Version 1 has no grids, and its cells stream on main.
    CHECK_FALSE(refusal(world("1", R"([{"name": "g"}])", "")).empty());
    CHECK(refusal(world("1", "", R"("grid": "main", )")).empty());
    CHECK_FALSE(refusal(world("1", "", R"("grid": "props", )")).empty());
}

TEST_CASE("world layout: a cell's bounds keep a double's precision 100 km from the origin")
{
    assets::world_layout layout;
    layout.cells.push_back({.name = "far",
                            .scene = "far.scene.json",
                            .min = core::math::dvec3{100000.37, -100000.81, 0.0},
                            .max = core::math::dvec3{100032.37, -99968.81, 8.0}});
    const std::optional<assets::world_layout> again = assets::parse_world_layout(assets::to_json(layout));
    REQUIRE(again.has_value());
    REQUIRE(again->cells.size() == 1);
    CHECK(again->cells[0].min.x == 100000.37);
    CHECK(again->cells[0].min.y == -100000.81);
    CHECK(again->cells[0].max.x == 100032.37);
}

TEST_CASE("world layout: a grid's activation range is read and written, and never reaches past its loading range")
{
    const std::string text = R"({"format": "alphaengine.world", "version": 2,
        "grids": [{"name": "g", "loading_range": 64, "activation_range": 16}], "cells": []})";
    const std::optional<assets::world_layout> layout = assets::parse_world_layout(text);
    REQUIRE(layout.has_value());
    REQUIRE(layout->grids.size() == 1);
    CHECK(layout->grids[0].activation_range == doctest::Approx(16.0f));
    const std::optional<assets::world_layout> again = assets::parse_world_layout(assets::to_json(*layout));
    REQUIRE(again.has_value());
    CHECK(again->grids[0].activation_range == doctest::Approx(16.0f));

    CHECK_FALSE(refusal(R"({"format": "alphaengine.world", "version": 2,
        "grids": [{"name": "g", "loading_range": 8, "activation_range": 16}], "cells": []})")
                    .empty());
    CHECK_FALSE(refusal(R"({"format": "alphaengine.world", "version": 2,
        "grids": [{"name": "g", "activation_range": -1}], "cells": []})")
                    .empty());
    // A grid that loads by the sources' radii may still activate within a range of its own.
    CHECK(refusal(R"({"format": "alphaengine.world", "version": 2,
        "grids": [{"name": "g", "activation_range": 16}], "cells": []})")
              .empty());
}

TEST_CASE("world layout: the camera source's radius, activation radius and priority are read and written")
{
    const std::optional<assets::world_layout> layout = assets::parse_world_layout(R"({"format": "alphaengine.world",
        "version": 2, "streaming": {"camera_radius": 128, "camera_activation_radius": 32, "camera_priority": -2},
        "cells": []})");
    REQUIRE(layout.has_value());
    CHECK(layout->streaming.camera_radius == doctest::Approx(128.0f));
    CHECK(layout->streaming.camera_activation_radius == doctest::Approx(32.0f));
    CHECK(layout->streaming.camera_priority == -2);
    const std::optional<assets::world_layout> again = assets::parse_world_layout(assets::to_json(*layout));
    REQUIRE(again.has_value());
    CHECK(again->streaming.camera_radius == doctest::Approx(128.0f));
    CHECK(again->streaming.camera_priority == -2);

    // Without a camera radius the camera is no source.
    const std::optional<assets::world_layout> none =
        assets::parse_world_layout(R"({"format": "alphaengine.world", "version": 2, "cells": []})");
    REQUIRE(none.has_value());
    CHECK(none->streaming.camera_radius == 0.0f);
    CHECK_FALSE(refusal(R"({"format": "alphaengine.world", "version": 2, "streaming": {"camera_radius": -1},
        "cells": []})")
                    .empty());
    CHECK_FALSE(refusal(R"({"format": "alphaengine.world", "version": 2, "streaming": {"camera_priority": 1.5},
        "cells": []})")
                    .empty());
}

TEST_CASE("world layout: a world's data layers and its cells' layered parts are read and written")
{
    constexpr const char* k_layered = R"({
    "format": "alphaengine.world",
    "version": 2,
    "persistent_level": "persistent.scene.json",
    "data_layers": [ { "name": "night", "initial_state": "unloaded" },
                     { "name": "quest", "initial_state": "loaded" },
                     { "name": "blockout", "editor_only": true } ],
    "cells": [
        { "name": "a", "scene": "a.scene.json", "bounds": { "min": [0, 0, 0], "max": [8, 8, 8] },
          "parts": [ { "layers": "night", "scene": "a__night.scene.json" },
                     { "layers": "night+quest", "scene": "a__night+quest.scene.json" } ] },
        { "name": "b", "bounds": { "min": [8, 0, 0], "max": [16, 8, 8] },
          "parts": [ { "layers": "blockout", "scene": "b__blockout.scene.json" } ] }
    ]
})";
    std::string error;
    const std::optional<assets::world_layout> layout = assets::parse_world_layout(k_layered, &error);
    REQUIRE_MESSAGE(layout.has_value(), error);
    REQUIRE(layout->data_layers.size() == 3);
    CHECK(layout->data_layers[0].initial_state == assets::data_layer_state::unloaded);
    CHECK(layout->data_layers[1].initial_state == assets::data_layer_state::loaded);
    CHECK(layout->data_layers[2].initial_state == assets::data_layer_state::activated);
    CHECK(layout->data_layers[2].editor_only);
    REQUIRE(layout->cells[0].parts.size() == 2);
    CHECK(assets::layer_set_names(layout->cells[0].parts[1].layers) == std::vector<std::string>{"night", "quest"});
    CHECK(layout->cells[1].scene.empty());
    REQUIRE(layout->cells[1].parts.size() == 1);

    const std::optional<assets::world_layout> again = assets::parse_world_layout(assets::to_json(*layout), &error);
    REQUIRE_MESSAGE(again.has_value(), error);
    REQUIRE(again->data_layers.size() == 3);
    CHECK(again->data_layers[0].initial_state == assets::data_layer_state::unloaded);
    CHECK(again->data_layers[2].editor_only);
    CHECK(again->cells[0].parts[1].scene == "a__night+quest.scene.json");
    CHECK(again->cells[1].scene.empty());
}

TEST_CASE("world layout: data layers and parts that are wrong are refused")
{
    const auto world = [](const std::string& layers, const std::string& cell)
    {
        return R"({"format":"alphaengine.world","version":2,"persistent_level":"p.scene.json","data_layers":)" +
               layers + R"(,"cells":[)" + cell + "]}";
    };
    const std::string plain_cell = R"({"name":"a","scene":"a.scene.json","bounds":{"min":[0,0,0],"max":[1,1,1]}})";
    CHECK_FALSE(refusal(world(R"([{"name":"a.b"}])", plain_cell)).empty());
    CHECK_FALSE(refusal(world(R"([{"name":"a+b"}])", plain_cell)).empty());
    CHECK_FALSE(refusal(world(R"([{"name":"x"},{"name":"x"}])", plain_cell)).empty());
    CHECK_FALSE(refusal(world(R"([{"name":"x","initial_state":"on"}])", plain_cell)).empty());
    CHECK_FALSE(refusal(world(R"([{"name":"x","editor_only":1}])", plain_cell)).empty());
    CHECK_FALSE(
        refusal(world(R"([{"name":"x"}])",
                      R"({"name":"a","bounds":{"min":[0,0,0],"max":[1,1,1]},"parts":[{"layers":"y","scene":"s"}]})"))
            .empty());
    CHECK_FALSE(
        refusal(world(R"([{"name":"x"}])",
                      R"({"name":"a","bounds":{"min":[0,0,0],"max":[1,1,1]},"parts":[{"layers":"x","scene":"s"},)"
                      R"({"layers":"x","scene":"t"}]})"))
            .empty());
    CHECK_FALSE(refusal(world("[]", R"({"name":"a","bounds":{"min":[0,0,0],"max":[1,1,1]}})")).empty());
    CHECK(refusal(world(R"([{"name":"x"}])",
                        R"({"name":"a","bounds":{"min":[0,0,0],"max":[1,1,1]},"parts":[{"layers":"x","scene":"s"}]})"))
              .empty());
    CHECK(assets::parse_data_layer_state("loaded") == assets::data_layer_state::loaded);
    CHECK_FALSE(assets::parse_data_layer_state("enabled").has_value());
}

TEST_CASE("world layout: the coarser HLOD levels and their nodes are read, written and checked")
{
    assets::world_layout layout;
    layout.streaming.hlod_distance = 100.0f;
    layout.streaming.hlod_levels = {400.0f, 1600.0f};
    layout.cells = {
        {.name = "a", .scene = "a.scene.json", .min = core::math::dvec3{0, 0, 0}, .max = core::math::dvec3{10, 10, 10}},
        {.name = "b",
         .scene = "b.scene.json",
         .min = core::math::dvec3{10, 0, 0},
         .max = core::math::dvec3{20, 10, 10}}};
    layout.hlod_nodes = {{.level = 1,
                          .grid = "main",
                          .min = core::math::dvec3{0, 0, 0},
                          .max = core::math::dvec3{20, 10, 10},
                          .hlod = "w.hlod/n.scene.json",
                          .cells = {"a", "b"}}};
    std::string error;
    const std::optional<assets::world_layout> again = assets::parse_world_layout(assets::to_json(layout), &error);
    REQUIRE_MESSAGE(again.has_value(), error);
    REQUIRE(again->streaming.hlod_levels.size() == 2);
    CHECK(again->streaming.hlod_levels[1] == doctest::Approx(1600.0f));
    REQUIRE(again->hlod_nodes.size() == 1);
    CHECK(again->hlod_nodes[0].cells == std::vector<std::string>{"a", "b"});
    CHECK(again->hlod_nodes[0].max.x == doctest::Approx(20.0));

    const auto world = [](const std::string& streaming, const std::string& nodes)
    {
        return R"({"format":"alphaengine.world","version":2,"streaming":)" + streaming +
               R"(,"cells":[{"name":"a","scene":"a.scene.json","bounds":{"min":[0,0,0],"max":[1,1,1]}}])" + nodes + "}";
    };
    // Each level beyond the one before, the first beyond the cells' HLOD distance.
    CHECK_FALSE(refusal(world(R"({"hlod_distance":100,"hlod_levels":[50]})", "")).empty());
    CHECK_FALSE(refusal(world(R"({"hlod_distance":100,"hlod_levels":[400,300]})", "")).empty());
    CHECK_FALSE(refusal(world(R"({"hlod_levels":[400]})", "")).empty());
    // A node of a level the world has not, or naming a cell it has not.
    const std::string levels = R"({"hlod_distance":100,"hlod_levels":[400]})";
    CHECK_FALSE(
        refusal(world(levels, R"(,"hlod_nodes":[{"level":2,"min":[0,0,0],"max":[1,1,1],"hlod":"n","cells":["a"]}])"))
            .empty());
    CHECK_FALSE(
        refusal(world(levels, R"(,"hlod_nodes":[{"level":1,"min":[0,0,0],"max":[1,1,1],"hlod":"n","cells":["z"]}])"))
            .empty());
    CHECK(refusal(world(levels, R"(,"hlod_nodes":[{"level":1,"min":[0,0,0],"max":[1,1,1],"hlod":"n","cells":["a"]}])"))
              .empty());
    // Nodes, as grids and data layers, are of a world of version 2.
    std::string first_version =
        world(levels, R"(,"hlod_nodes":[{"level":1,"min":[0,0,0],"max":[1,1,1],"hlod":"n","cells":["a"]}])");
    first_version.replace(first_version.find("\"version\":2"), 11, "\"version\":1");
    CHECK_FALSE(refusal(first_version).empty());
}
