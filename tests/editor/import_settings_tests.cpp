// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <string>

#include <nlohmann/json.hpp>

#include <assets/asset_database.hpp>
#include <core/guid.hpp>
#include <core/log.hpp>
#include <editor/import_settings.hpp>
#include <tests/support/test_support.hpp>

namespace
{
    // A content root with a texture, a model and a sound, scanned.
    struct settings_fixture
    {
        settings_fixture()
        {
            directory.write_file("textures/brick.png", "brick");
            directory.write_file("models/crate.gltf", "{}");
            directory.write_file("sfx/hit.wav", "hit");
            directory.write_file("scripts/spin.lua", "return {}");
            rescan();
        }

        void rescan()
        {
            const tests::scoped_log_level quiet{core::logging::verbosity::error};
            database.scan();
        }

        nlohmann::json meta_of(const std::string& asset) const
        {
            return nlohmann::json::parse(tests::read_file(directory.path() / (asset + ".meta")));
        }

        tests::temporary_directory directory;
        assets::asset_database database{directory.path()};
    };
} // namespace

TEST_CASE("import settings: textures, models and audio have a schema, other assets none")
{
    CHECK(editor::import_settings_schema("texture").size() == 3);
    CHECK(editor::import_settings_schema("model").size() == 3);
    CHECK(editor::import_settings_schema("audio").size() == 1);
    CHECK(editor::import_settings_schema("script").empty());
    CHECK(editor::import_settings_schema("").empty());
}

TEST_CASE("import settings: what a meta lacks or holds wrongly reads as the default, other keys are kept")
{
    const nlohmann::json stored = {{"color_space", "linear"}, {"mipmaps", "yes"}, {"custom", 3}};
    const nlohmann::json settings = editor::effective_import_settings("texture", stored);
    CHECK(settings["color_space"] == "linear");
    CHECK(settings["mipmaps"] == true);
    CHECK(settings["compression"] == "none");
    CHECK(settings["custom"] == 3);

    const nlohmann::json model = editor::effective_import_settings("model", nlohmann::json::array());
    CHECK(model["scale"] == 1.0);
    CHECK(model["optimize"] == true);
    CHECK(model["lods"] == true);
    CHECK(editor::effective_import_settings("audio", {})["streaming"] == "auto");
}

TEST_CASE("import settings: values are checked against the schema")
{
    const auto& texture = editor::import_settings_schema("texture");
    CHECK(editor::valid_import_setting(texture[0], "srgb"));
    CHECK_FALSE(editor::valid_import_setting(texture[0], "rgb"));
    CHECK_FALSE(editor::valid_import_setting(texture[1], 1));
    const auto& model = editor::import_settings_schema("model");
    CHECK(editor::valid_import_setting(model[0], 2.5));
    CHECK_FALSE(editor::valid_import_setting(model[0], 0.0));
}

TEST_CASE("import settings: an edit is written to the meta and survives a reimport and a rescan")
{
    settings_fixture fixture;
    const core::guid brick = fixture.database.guid_of("textures/brick.png").value();
    nlohmann::json settings =
        editor::effective_import_settings("texture", fixture.database.find("textures/brick.png")->settings);
    settings["color_space"] = "linear";
    settings["mipmaps"] = false;
    std::string error;
    REQUIRE(editor::write_import_settings(fixture.database, "textures/brick.png", settings, error));
    CHECK(fixture.meta_of("textures/brick.png")["settings"]["color_space"] == "linear");

    // The file changes on disk; a reimport reads it again under the same GUID and settings.
    fixture.directory.write_file("textures/brick.png", "new brick");
    {
        const tests::scoped_log_level quiet{core::logging::verbosity::error};
        REQUIRE(editor::reimport_asset(fixture.database, "textures/brick.png", error));
    }
    CHECK(fixture.database.guid_of("textures/brick.png") == brick);
    CHECK(fixture.database.find("textures/brick.png")->settings["mipmaps"] == false);
    CHECK(fixture.meta_of("textures/brick.png")["source_hash"] == assets::source_hash_of("new brick"));

    nlohmann::json audio = editor::effective_import_settings("audio", {});
    audio["streaming"] = "stream";
    REQUIRE(editor::write_import_settings(fixture.database, "sfx/hit.wav", audio, error));
    fixture.rescan();
    CHECK(fixture.database.find("sfx/hit.wav")->settings["streaming"] == "stream");
}

TEST_CASE("import settings: an invalid value or a missing asset is refused and writes nothing")
{
    settings_fixture fixture;
    const nlohmann::json before = fixture.meta_of("models/crate.gltf");
    std::string error;
    CHECK_FALSE(editor::write_import_settings(fixture.database, "models/crate.gltf", {{"scale", -1.0}}, error));
    CHECK_FALSE(error.empty());
    CHECK(fixture.meta_of("models/crate.gltf") == before);
    CHECK_FALSE(editor::write_import_settings(fixture.database, "models/missing.gltf", {{"scale", 2.0}}, error));
    {
        const tests::scoped_log_level quiet{core::logging::verbosity::fatal};
        CHECK_FALSE(editor::reimport_asset(fixture.database, "models/missing.gltf", error));
    }
}
