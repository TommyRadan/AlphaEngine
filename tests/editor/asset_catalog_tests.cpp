// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include <assets/asset_database.hpp>
#include <core/log.hpp>
#include <editor/asset_catalog.hpp>
#include <tests/support/test_support.hpp>

namespace
{
    std::vector<std::string> paths(const std::vector<editor::folder_entry>& entries)
    {
        std::vector<std::string> result;
        for (const editor::folder_entry& entry : entries)
        {
            result.push_back(entry.path);
        }
        return result;
    }

    // A content root with textures, a model and a script in folders, scanned.
    struct catalog_fixture
    {
        catalog_fixture()
        {
            directory.write_file("textures/Brick.png", "brick");
            directory.write_file("textures/stone.png", "stone");
            directory.write_file("models/crate.gltf", "{}");
            directory.write_file("models/props/barrel.glb", "barrel");
            directory.write_file("scripts/brick_wall.lua", "return {}");
            directory.write_file("readme.txt", "notes");
            const tests::scoped_log_level quiet{core::logging::verbosity::error};
            database.scan();
        }

        tests::temporary_directory directory;
        assets::asset_database database{directory.path()};
    };
} // namespace

TEST_CASE("asset catalog: an entry's kind follows its importer, and a folder is a folder")
{
    CHECK(editor::kind_of_importer("texture") == editor::asset_kind::texture);
    CHECK(editor::kind_of_importer("model") == editor::asset_kind::model);
    CHECK(editor::kind_of_importer("audio") == editor::asset_kind::audio);
    CHECK(editor::kind_of_importer("ui") == editor::asset_kind::ui);
    CHECK(editor::kind_of_importer("") == editor::asset_kind::other);
    editor::folder_entry folder;
    folder.is_folder = true;
    CHECK(editor::kind_of(folder) == editor::asset_kind::folder);
    CHECK(std::string{editor::kind_label(editor::asset_kind::texture)} == "Textures");
}

TEST_CASE("asset catalog: a folder lists the entries whose kind passes, and folders always")
{
    catalog_fixture fixture;
    editor::asset_filter filter;
    CHECK(paths(editor::filter_assets(fixture.database, "", filter)) ==
          std::vector<std::string>{"models", "scripts", "textures", "readme.txt"});

    filter.kinds = editor::kind_bit(editor::asset_kind::model);
    CHECK(paths(editor::filter_assets(fixture.database, "", filter)) ==
          std::vector<std::string>{"models", "scripts", "textures"});
    CHECK(paths(editor::filter_assets(fixture.database, "models", filter)) ==
          std::vector<std::string>{"models/props", "models/crate.gltf"});
    CHECK(paths(editor::filter_assets(fixture.database, "textures", filter)).empty());
}

TEST_CASE("asset catalog: a search lists every asset under the root whose name holds it, ignoring case")
{
    catalog_fixture fixture;
    editor::asset_filter filter;
    filter.search = "BRICK";
    CHECK(paths(editor::filter_assets(fixture.database, "models", filter)) ==
          std::vector<std::string>{"scripts/brick_wall.lua", "textures/Brick.png"});

    filter.kinds = editor::kind_bit(editor::asset_kind::texture);
    CHECK(paths(editor::filter_assets(fixture.database, "", filter)) == std::vector<std::string>{"textures/Brick.png"});

    filter.search = "bar";
    filter.kinds = ~0u;
    CHECK(paths(editor::filter_assets(fixture.database, "", filter)) ==
          std::vector<std::string>{"models/props/barrel.glb"});
}

TEST_CASE("asset catalog: the folder tree lists every folder, depth first")
{
    catalog_fixture fixture;
    CHECK(editor::list_folders(fixture.database) ==
          std::vector<std::string>{"models", "models/props", "scripts", "textures"});
}

TEST_CASE("asset catalog: a dropped asset references what a field of its type takes")
{
    CHECK(editor::field_reference("texture", "textures/brick.png", "texture") == "textures/brick.png");
    CHECK(editor::field_reference("mesh", "models/crate.gltf", "model") == "gltf:models/crate.gltf#mesh0/prim0");
    CHECK(editor::field_reference("audio", "sfx/hit.wav", "audio") == "sfx/hit.wav");
    CHECK(editor::field_reference("script", "scripts/spin.lua", "script") == "scripts/spin.lua");
    CHECK_FALSE(editor::field_reference("texture", "models/crate.gltf", "model").has_value());
    CHECK_FALSE(editor::field_reference("mesh", "textures/brick.png", "texture").has_value());
    CHECK_FALSE(editor::field_reference("texture", "readme.txt", "").has_value());
}

TEST_CASE("asset catalog: a thumbnail's key changes with the file and the import settings, not with a rename")
{
    catalog_fixture fixture;
    const assets::asset_record* brick = fixture.database.find("textures/Brick.png");
    REQUIRE(brick != nullptr);
    const std::string key = editor::thumbnail_key(fixture.database, *brick);
    CHECK_FALSE(key.empty());
    CHECK(editor::thumbnail_key(fixture.database, *brick) == key);

    assets::asset_record changed = *brick;
    changed.settings["color_space"] = "linear";
    CHECK(editor::thumbnail_key(fixture.database, changed) != key);

    const std::filesystem::path file = fixture.directory.path() / "textures/Brick.png";
    std::filesystem::last_write_time(file, std::filesystem::last_write_time(file) + std::chrono::seconds{5});
    CHECK(editor::thumbnail_key(fixture.database, *brick) != key);

    assets::asset_record missing = *brick;
    missing.path = "textures/gone.png";
    CHECK(editor::thumbnail_key(fixture.database, missing).empty());
}
