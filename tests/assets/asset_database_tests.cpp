// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cstddef>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include <assets/asset_database.hpp>
#include <assets/engine_content.hpp>
#include <core/guid.hpp>
#include <core/log.hpp>
#include <core/os/os.hpp>
#include <core/vfs/archive.hpp>
#include <core/vfs/byte_source.hpp>
#include <tests/support/test_support.hpp>

namespace
{
    // The document of the meta file beside @p asset in @p directory.
    nlohmann::json meta_of(const tests::temporary_directory& directory, const std::string& asset)
    {
        return nlohmann::json::parse(tests::read_file(directory.path() / (asset + ".meta")));
    }

    core::guid guid_in_meta(const tests::temporary_directory& directory, const std::string& asset)
    {
        return core::guid::parse(meta_of(directory, asset)["guid"].get<std::string>()).value();
    }

    // Moves @p from to @p to inside @p directory, creating @p to's directory.
    void move_file(const tests::temporary_directory& directory, const std::string& from, const std::string& to)
    {
        const std::filesystem::path target = directory.path() / to;
        std::filesystem::create_directories(target.parent_path());
        std::filesystem::rename(directory.path() / from, target);
    }

    // A scan with the log kept to errors: moves and orphans are warned about by design.
    assets::scan_report quiet_scan(assets::asset_database& database)
    {
        const tests::scoped_log_level quiet{core::logging::verbosity::error};
        return database.scan();
    }
} // namespace

TEST_CASE("asset database: importers are chosen by extension, and only asset files are claimed")
{
    CHECK(assets::importer_for("textures/brick.PNG") == "texture");
    CHECK(assets::importer_for("sky.ktx2") == "texture");
    CHECK(assets::importer_for("models/duck.glb") == "model");
    CHECK(assets::importer_for("models/duck.gltf") == "model");
    CHECK(assets::importer_for("scenes/start.scene.json") == "scene");
    CHECK(assets::importer_for("crate.prefab.json") == "prefab");
    CHECK(assets::importer_for("hud.ui.json") == "ui");
    CHECK(assets::importer_for("anims/hero.animgraph.json") == "animation_graph");
    CHECK(assets::importer_for("foliage/meadow.foliage.json") == "foliage_layer");
    CHECK(assets::importer_for("foliage/meadow.foliage") == "foliage");
    CHECK(assets::importer_for("scripts/bob.lua") == "script");
    CHECK(assets::importer_for("sfx/hit.wav") == "audio");
    CHECK(assets::importer_for("music/theme.opus") == "audio");
    CHECK(assets::importer_for("audio/Master.bank") == "audio_bank");
    CHECK(assets::importer_for("audio/Init.bnk") == "audio_bank");
    CHECK(assets::importer_for("audio/12345.wem") == "audio_bank");
    CHECK(assets::importer_for("fonts/inter.ttf") == "font");
    CHECK(assets::importer_for("shaders/blur.hlsl") == "shader");
    CHECK(assets::importer_for("shaders/include/blur_common.hlsli") == "shader");
    CHECK(assets::importer_for("brick.png.meta").empty());
    CHECK(assets::importer_for("models/duck.bin").empty());
    CHECK(assets::importer_for("settings.json").empty());
    CHECK(assets::importer_for("README").empty());

    CHECK(assets::default_import_settings("texture") ==
          nlohmann::json{{"color_space", "srgb"}, {"mipmaps", true}, {"compression", "none"}});
    CHECK(assets::default_import_settings("model") == nlohmann::json{{"scale", 1.0}, {"lightmap", false}});
    CHECK(assets::default_import_settings("audio") == nlohmann::json{{"format", "source"}});
    CHECK(assets::default_import_settings("script") == nlohmann::json::object());
}

TEST_CASE("asset database: the source hash tells contents apart and ignores CRLF line endings")
{
    CHECK(assets::source_hash_of("").size() == 16);
    CHECK(assets::source_hash_of("brick") != assets::source_hash_of("brisk"));
    CHECK(assets::source_hash_of("one\r\ntwo\r\n") == assets::source_hash_of("one\ntwo\n"));
    CHECK(assets::source_hash_of("one\rtwo") != assets::source_hash_of("onetwo"));
    CHECK(assets::source_hash_of("\r") != assets::source_hash_of(""));
}

TEST_CASE("asset database: a scan gives every asset a meta file and a GUID, and a second scan keeps them")
{
    tests::temporary_directory directory;
    directory.write_file("textures/brick.png", "brick pixels");
    directory.write_file("models/duck.glb", "duck bytes");
    directory.write_file("models/duck.bin", "not an asset");
    directory.write_file("notes.txt", "not an asset either");
    directory.write_file(".hidden/secret.png", "skipped");

    assets::asset_database database{directory.path()};
    const assets::scan_report first = quiet_scan(database);
    CHECK(first.created == std::vector<std::string>{"models/duck.glb", "textures/brick.png"});
    REQUIRE(database.records().size() == 2);
    CHECK_FALSE(std::filesystem::exists(directory.path() / "models/duck.bin.meta"));
    CHECK_FALSE(std::filesystem::exists(directory.path() / ".hidden/secret.png.meta"));

    const nlohmann::json meta = meta_of(directory, "textures/brick.png");
    CHECK(meta["format"] == "alphaengine.meta");
    CHECK(meta["version"] == 1);
    CHECK(meta["importer"] == "texture");
    CHECK(meta["settings"] == assets::default_import_settings("texture"));
    CHECK(meta["source_hash"] == assets::source_hash_of("brick pixels"));

    const core::guid brick = guid_in_meta(directory, "textures/brick.png");
    CHECK(database.guid_of("textures/brick.png") == brick);
    CHECK(database.path_of(brick) == "textures/brick.png");
    REQUIRE(database.find(brick) != nullptr);
    CHECK(database.find(brick)->importer == "texture");
    CHECK(database.find("textures/brick.png") == database.find(brick));
    CHECK(database.find(core::guid::generate()) == nullptr);

    const std::string meta_text = tests::read_file(directory.path() / "textures/brick.png.meta");
    assets::asset_database again{directory.path()};
    const assets::scan_report second = quiet_scan(again);
    CHECK(second.created.empty());
    CHECK(again.guid_of("textures/brick.png") == brick);
    CHECK(tests::read_file(directory.path() / "textures/brick.png.meta") == meta_text);
}

TEST_CASE("asset database: an asset renamed or moved together with its meta keeps its GUID")
{
    tests::temporary_directory directory;
    directory.write_file("textures/brick.png", "brick pixels");
    assets::asset_database database{directory.path()};
    quiet_scan(database);
    const core::guid brick = database.guid_of("textures/brick.png").value();

    move_file(directory, "textures/brick.png", "walls/old_brick.png");
    move_file(directory, "textures/brick.png.meta", "walls/old_brick.png.meta");
    const assets::scan_report report = quiet_scan(database);
    CHECK(report.created.empty());
    CHECK(report.moved.empty());
    CHECK(database.path_of(brick) == "walls/old_brick.png");
    CHECK(database.find("textures/brick.png") == nullptr);
    // The old path still names the asset for a reference made before the move.
    CHECK(database.guid_of("textures/brick.png") == brick);
}

TEST_CASE("asset database: a former path names its asset until another asset stands there or it is gone")
{
    tests::temporary_directory directory;
    directory.write_file("a.png", "first");
    assets::asset_database database{directory.path()};
    quiet_scan(database);
    const core::guid first = database.guid_of("a.png").value();

    move_file(directory, "a.png", "b.png");
    move_file(directory, "a.png.meta", "b.png.meta");
    quiet_scan(database);
    move_file(directory, "b.png", "c.png");
    move_file(directory, "b.png.meta", "c.png.meta");
    quiet_scan(database);
    CHECK(database.guid_of("a.png") == first);
    CHECK(database.guid_of("b.png") == first);
    CHECK(database.guid_of("c.png") == first);

    // A new asset at a former path is that path's asset.
    directory.write_file("a.png", "second");
    quiet_scan(database);
    const std::optional<core::guid> second = database.guid_of("a.png");
    REQUIRE(second.has_value());
    CHECK(*second != first);

    // A former path of an asset that is gone names nothing.
    std::filesystem::remove(directory.path() / "c.png");
    std::filesystem::remove(directory.path() / "c.png.meta");
    quiet_scan(database);
    CHECK_FALSE(database.guid_of("b.png").has_value());
}

TEST_CASE("asset database: import settings are written to the meta, keeping its other keys")
{
    tests::temporary_directory directory;
    directory.write_file("brick.png", "brick pixels");
    assets::asset_database database{directory.path()};
    quiet_scan(database);
    nlohmann::json meta = meta_of(directory, "brick.png");
    meta["note"] = "kept";
    directory.write_file("brick.png.meta", meta.dump());
    quiet_scan(database);

    nlohmann::json settings = database.find("brick.png")->settings;
    settings["color_space"] = "linear";
    std::string error;
    REQUIRE(database.set_import_settings("brick.png", settings, error));
    CHECK(database.find("brick.png")->settings["color_space"] == "linear");
    const nlohmann::json written = meta_of(directory, "brick.png");
    CHECK(written["settings"]["color_space"] == "linear");
    CHECK(written["note"] == "kept");
    CHECK(written["guid"] == meta["guid"]);
    quiet_scan(database);
    CHECK(database.find("brick.png")->settings["color_space"] == "linear");

    CHECK_FALSE(database.set_import_settings("missing.png", settings, error));
    CHECK_FALSE(database.set_import_settings("brick.png", nlohmann::json::array(), error));
    assets::asset_database read_only{directory.path(), false};
    quiet_scan(read_only);
    CHECK_FALSE(read_only.set_import_settings("brick.png", settings, error));
    CHECK_FALSE(error.empty());
}

TEST_CASE("asset database: an asset renamed or moved without its meta is found by its content and keeps its GUID")
{
    tests::temporary_directory directory;
    directory.write_file("textures/brick.png", "brick pixels");
    directory.write_file("models/duck.glb", "duck bytes");
    assets::asset_database database{directory.path()};
    quiet_scan(database);
    const core::guid brick = database.guid_of("textures/brick.png").value();
    const core::guid duck = database.guid_of("models/duck.glb").value();

    // A hand-edited setting travels with the GUID.
    {
        nlohmann::json meta = meta_of(directory, "textures/brick.png");
        meta["settings"]["color_space"] = "linear";
        directory.write_file("textures/brick.png.meta", meta.dump(4));
    }

    move_file(directory, "textures/brick.png", "walls/brick_wall.png");
    move_file(directory, "models/duck.glb", "models/rubber_duck.glb");
    const assets::scan_report report = quiet_scan(database);
    CHECK(report.moved == std::vector<std::string>{"models/rubber_duck.glb", "walls/brick_wall.png"});
    CHECK(report.created.empty());
    CHECK(report.orphaned.empty());
    CHECK(database.path_of(brick) == "walls/brick_wall.png");
    CHECK(database.path_of(duck) == "models/rubber_duck.glb");
    CHECK(database.find(brick)->settings["color_space"] == "linear");
    CHECK(guid_in_meta(directory, "walls/brick_wall.png") == brick);
    CHECK_FALSE(std::filesystem::exists(directory.path() / "textures/brick.png.meta"));
}

TEST_CASE("asset database: an edited asset keeps its GUID and its meta's hash follows the content")
{
    tests::temporary_directory directory;
    directory.write_file("brick.png", "brick pixels");
    assets::asset_database database{directory.path()};
    quiet_scan(database);
    const core::guid brick = database.guid_of("brick.png").value();

    directory.write_file("brick.png", "repainted brick pixels");
    quiet_scan(database);
    CHECK(database.guid_of("brick.png") == brick);
    CHECK(meta_of(directory, "brick.png")["source_hash"] == assets::source_hash_of("repainted brick pixels"));

    // Then moved without its meta: found by the refreshed hash.
    move_file(directory, "brick.png", "wall.png");
    const assets::scan_report report = quiet_scan(database);
    CHECK(report.moved == std::vector<std::string>{"wall.png"});
    CHECK(database.guid_of("wall.png") == brick);
}

TEST_CASE("asset database: a copy made together with its meta gets a GUID of its own")
{
    tests::temporary_directory directory;
    directory.write_file("a/brick.png", "brick pixels");
    assets::asset_database database{directory.path()};
    quiet_scan(database);
    const core::guid brick = database.guid_of("a/brick.png").value();

    std::filesystem::create_directories(directory.path() / "b");
    std::filesystem::copy_file(directory.path() / "a/brick.png", directory.path() / "b/brick.png");
    std::filesystem::copy_file(directory.path() / "a/brick.png.meta", directory.path() / "b/brick.png.meta");
    const assets::scan_report report = quiet_scan(database);
    CHECK(report.reassigned == std::vector<std::string>{"b/brick.png"});
    CHECK(database.guid_of("a/brick.png") == brick);
    const std::optional<core::guid> copy = database.guid_of("b/brick.png");
    REQUIRE(copy.has_value());
    CHECK(*copy != brick);
    CHECK(guid_in_meta(directory, "b/brick.png") == *copy);
}

TEST_CASE("asset database: a meta whose asset is gone is reported and left; an ambiguous match makes a new GUID")
{
    tests::temporary_directory directory;
    directory.write_file("one.png", "same pixels");
    directory.write_file("two.png", "same pixels");
    assets::asset_database database{directory.path()};
    quiet_scan(database);
    const core::guid one = database.guid_of("one.png").value();
    const core::guid two = database.guid_of("two.png").value();

    // Both moved without their metas: their content cannot tell them apart.
    move_file(directory, "one.png", "x/one.png");
    move_file(directory, "two.png", "x/two.png");
    const assets::scan_report report = quiet_scan(database);
    CHECK(report.moved.empty());
    CHECK(report.created == std::vector<std::string>{"x/one.png", "x/two.png"});
    CHECK(report.orphaned == std::vector<std::string>{"one.png.meta", "two.png.meta"});
    CHECK(std::filesystem::exists(directory.path() / "one.png.meta"));
    CHECK(database.guid_of("x/one.png") != one);
    CHECK(database.guid_of("x/two.png") != two);
    CHECK_FALSE(database.path_of(one).has_value());
}

TEST_CASE("asset database: a read-only database writes nothing and maps only the assets that have a meta")
{
    tests::temporary_directory directory;
    directory.write_file("brick.png", "brick pixels");
    directory.write_file("duck.glb", "duck bytes");
    {
        assets::asset_database writer{directory.path()};
        quiet_scan(writer);
    }
    const core::guid brick = guid_in_meta(directory, "brick.png");
    directory.write_file("new.png", "new pixels");
    move_file(directory, "duck.glb", "rubber_duck.glb");
    const core::guid duck = core::guid::parse(meta_of(directory, "duck.glb")["guid"].get<std::string>()).value();

    assets::asset_database reader{directory.path(), false};
    const assets::scan_report report = quiet_scan(reader);
    CHECK(report.created.empty());
    CHECK(report.moved == std::vector<std::string>{"rubber_duck.glb"});
    CHECK(reader.guid_of("brick.png") == brick);
    CHECK(reader.guid_of("rubber_duck.glb") == duck);
    CHECK_FALSE(reader.guid_of("new.png").has_value());
    CHECK_FALSE(std::filesystem::exists(directory.path() / "new.png.meta"));
    CHECK_FALSE(std::filesystem::exists(directory.path() / "rubber_duck.glb.meta"));
    CHECK(std::filesystem::exists(directory.path() / "duck.glb.meta"));
}

TEST_CASE("asset database: invalid meta files are ignored, unknown keys are kept, a missing root scans empty")
{
    tests::temporary_directory directory;
    directory.write_file("brick.png", "brick pixels");
    directory.write_file("brick.png.meta", "{ not json");
    directory.write_file("duck.glb", "duck bytes");
    const std::string guid_text = core::guid::generate().to_string();
    directory.write_file("duck.glb.meta",
                         R"({"format": "alphaengine.meta", "version": 1, "guid": ")" + guid_text +
                             R"(", "importer": "model", "settings": {"scale": 0.01}, "author": "someone"})");

    assets::asset_database database{directory.path()};
    const assets::scan_report report = quiet_scan(database);
    CHECK(report.invalid == std::vector<std::string>{"brick.png.meta"});
    // The invalid meta is left as it is, and its asset out of the map, rather than losing the GUID it may hold.
    CHECK(report.created.empty());
    CHECK(tests::read_file(directory.path() / "brick.png.meta") == "{ not json");
    CHECK_FALSE(database.guid_of("brick.png").has_value());
    const nlohmann::json duck = meta_of(directory, "duck.glb");
    CHECK(duck["guid"] == guid_text);
    CHECK(duck["author"] == "someone");
    CHECK(duck["settings"]["scale"] == 0.01);
    CHECK(duck["source_hash"] == assets::source_hash_of("duck bytes"));
    CHECK(database.find(core::guid::parse(guid_text).value())->settings["scale"] == 0.01);

    assets::asset_database missing{directory.path() / "nowhere"};
    CHECK(quiet_scan(missing).created.empty());
    CHECK(missing.records().empty());
}

TEST_CASE("asset database: an added root lists its assets under its prefix, with GUIDs unique across the roots")
{
    tests::temporary_directory engine;
    engine.write_file("fonts/face.ttf", "engine face");
    engine.write_file("scripts/no_meta.lua", "return {}");
    tests::temporary_directory game;
    game.write_file("scripts/main.lua", "return {}");
    {
        // The engine's metas ship with it: give the font one.
        assets::asset_database writer{engine.path()};
        quiet_scan(writer);
        std::filesystem::remove(engine.path() / "scripts/no_meta.lua.meta");
    }
    const core::guid font = guid_in_meta(engine, "fonts/face.ttf");
    // A copy of the engine's font, made together with its meta, under the game's root.
    game.write_file("fonts/face_copy.ttf", "engine face");
    std::filesystem::copy_file(engine.path() / "fonts/face.ttf.meta", game.path() / "fonts/face_copy.ttf.meta");

    assets::asset_database database{game.path()};
    database.add_root("engine", engine.path());
    const assets::scan_report report = quiet_scan(database);

    CHECK(database.guid_of("engine:/fonts/face.ttf") == font);
    CHECK(database.path_of(font) == std::optional<std::string>{"engine:/fonts/face.ttf"});
    // The copy under the game's root is the one that gets a new GUID.
    CHECK(report.reassigned == std::vector<std::string>{"fonts/face_copy.ttf"});
    REQUIRE(database.guid_of("fonts/face_copy.ttf").has_value());
    CHECK(*database.guid_of("fonts/face_copy.ttf") != font);
    CHECK(guid_in_meta(game, "fonts/face_copy.ttf") != font);
    // The added root is read-only: its file without a meta stays out, and no meta is written there.
    CHECK_FALSE(database.guid_of("engine:/scripts/no_meta.lua").has_value());
    CHECK_FALSE(std::filesystem::exists(engine.path() / "scripts/no_meta.lua.meta"));
    CHECK(database.guid_of("scripts/main.lua").has_value());
    CHECK_FALSE(database.guid_of("fonts/face.ttf").has_value());

    std::string error;
    CHECK_FALSE(database.set_import_settings("engine:/fonts/face.ttf", nlohmann::json::object(), error));
    CHECK_FALSE(error.empty());

    CHECK(database.source_path("engine:/fonts/face.ttf") == engine.path() / "fonts/face.ttf");
    CHECK(database.source_path("scripts/main.lua") == game.path() / "scripts/main.lua");
    CHECK_FALSE(database.source_path("other:/x.lua").has_value());
}

TEST_CASE("asset database: every asset of the engine's content has its meta, and the default font is one")
{
    const std::filesystem::path root = std::filesystem::path{ALPHAENGINE_SOURCE_DIR} / "engine_content";
    const tests::temporary_directory empty;
    assets::asset_database database{empty.path(), false};
    database.add_root(std::string{assets::engine_content_prefix}, root);
    const assets::scan_report report = quiet_scan(database);
    CHECK(report.invalid.empty());
    CHECK(report.orphaned.empty());
    std::size_t claimed = 0;
    for (const auto& entry : std::filesystem::recursive_directory_iterator{root})
    {
        if (entry.is_regular_file() && !assets::importer_for(entry.path().filename().string()).empty())
        {
            ++claimed;
        }
    }
    CHECK(database.records().size() == claimed);
    const assets::asset_record* font = database.find(assets::default_font_path);
    REQUIRE(font != nullptr);
    CHECK(font->importer == "font");
}

TEST_CASE("asset database: cooked content with no local file is listed from the manifest in the root's mount")
{
    // A cooked archive whose bytes reach the database only through its
    // mount, as the web build's fetched archive does.
    const tests::temporary_directory cooked;
    assets::asset_record texture;
    texture.guid = core::guid::generate();
    texture.path = "textures/crate.png";
    texture.importer = "texture";
    texture.cooked = "cooked/crate.ktx2";
    REQUIRE(assets::write_asset_manifest(cooked.path() / std::string{assets::asset_manifest_name}, {texture}));
    cooked.write_file("cooked/crate.ktx2", "ktx2");
    const tests::temporary_directory output;
    std::string error;
    REQUIRE(core::write_archive_from_directory(cooked.path(), output.path() / "content.apak", error));
    std::vector<std::byte> bytes;
    REQUIRE(core::os::read_file(output.path() / "content.apak", bytes));

    const std::filesystem::path absent = output.path() / "fetched.apak";
    assets::asset_database without_mount{absent, false};
    {
        const tests::scoped_log_level quiet{core::logging::verbosity::fatal};
        without_mount.scan();
    }
    CHECK_FALSE(without_mount.cooked());
    CHECK(without_mount.records().empty());

    assets::asset_database database{absent, false};
    database.set_root_mount(std::make_shared<core::archive_mount>(
        std::make_shared<core::memory_byte_source>(std::move(bytes), "fetched.apak")));
    database.scan();
    CHECK(database.cooked());
    REQUIRE(database.records().size() == 1);
    CHECK(database.find(texture.guid) != nullptr);
    CHECK(database.cooked_path_of("textures/crate.png") == std::optional<std::string>{"cooked/crate.ktx2"});
}
