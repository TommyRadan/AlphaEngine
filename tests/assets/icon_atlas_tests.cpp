// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <optional>
#include <string>

#include <assets/asset_database.hpp>
#include <assets/icon_atlas.hpp>

TEST_CASE("icon atlas: a texture and its named rects are read")
{
    std::string error;
    const std::optional<assets::icon_atlas> atlas = assets::parse_icon_atlas(R"({
        "format": "alphaengine.icons", "version": 1, "texture": "ui/icons.png",
        "icons": { "coin": [0, 0, 32, 32], "heart": [32, 0, 32, 16] } })",
                                                                             error);
    REQUIRE(atlas.has_value());
    CHECK(atlas->texture == "ui/icons.png");
    REQUIRE(atlas->icons.size() == 2);
    CHECK(atlas->icons.at("heart") == assets::icon_rect{32.0f, 0.0f, 32.0f, 16.0f});
    CHECK(atlas->icons.find(std::string_view{"coin"}) != atlas->icons.end());
}

TEST_CASE("icon atlas: what is not an atlas is refused, naming why")
{
    std::string error;
    CHECK_FALSE(assets::parse_icon_atlas("{", error).has_value());
    CHECK_FALSE(assets::parse_icon_atlas(R"({ "format": "alphaengine.icons", "version": 2, "texture": "a.png",
                                              "icons": {} })",
                                         error)
                    .has_value());
    CHECK_FALSE(
        assets::parse_icon_atlas(R"({ "format": "alphaengine.icons", "version": 1, "icons": {} })", error).has_value());
    CHECK(error.find("texture") != std::string::npos);
    CHECK_FALSE(assets::parse_icon_atlas(R"({ "format": "alphaengine.icons", "version": 1, "texture": "a.png",
                                              "icons": { "coin": [0, 0, 0, 32] } })",
                                         error)
                    .has_value());
    CHECK(error.find("coin") != std::string::npos);
    CHECK_FALSE(assets::parse_icon_atlas(R"({ "format": "alphaengine.icons", "version": 1, "texture": "a.png",
                                              "icons": { "coin": [0, -1, 4, 4] } })",
                                         error)
                    .has_value());
}

TEST_CASE("icon atlas: the asset database claims an atlas file for its importer")
{
    CHECK(assets::importer_for("ui/icons.icons.json") == "icon_atlas");
    CHECK(assets::importer_for("ui/other.json").empty());
}
