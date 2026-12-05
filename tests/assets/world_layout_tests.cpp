// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <optional>
#include <string>

#include <assets/world_layout.hpp>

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
    CHECK_FALSE(refusal(R"({"format": "alphaengine.world", "version": 2, "cells": []})").empty());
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
