// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <filesystem>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include <assets/asset_database.hpp>
#include <assets/content_chunks.hpp>
#include <assets/cook.hpp>
#include <core/log.hpp>
#include <core/vfs/archive.hpp>
#include <tests/support/test_support.hpp>

namespace
{
    std::vector<assets::content_chunk> chunks_of(const char* text)
    {
        std::string error;
        std::optional<std::vector<assets::content_chunk>> chunks =
            assets::parse_content_chunks(nlohmann::json::parse(text), error);
        INFO(error);
        REQUIRE(chunks.has_value());
        return *chunks;
    }

    assets::asset_record record(const std::string& path, std::vector<std::string> labels = {})
    {
        assets::asset_record out;
        out.path = path;
        out.labels = std::move(labels);
        return out;
    }

    // The paths of the assets the manifest of the cooked content root @p root lists.
    std::set<std::string> manifest_paths(const std::filesystem::path& root)
    {
        const nlohmann::json manifest = nlohmann::json::parse(tests::read_file(root / "asset_manifest.json"));
        std::set<std::string> paths;
        for (const nlohmann::json& entry : manifest["assets"])
        {
            paths.insert(entry["path"].get<std::string>());
        }
        return paths;
    }
} // namespace

TEST_CASE("content chunks: a project's chunks read as stated, and what is not a chunk list is refused")
{
    const std::vector<assets::content_chunk> chunks = chunks_of(R"([
        {"name": "music", "directories": ["music/"]},
        {"name": "bonus", "requires": ["music"], "ships": false, "labels": ["bonus"],
         "scenes": ["scenes/bonus.scene.json"]}])");
    REQUIRE(chunks.size() == 2);
    CHECK(chunks[0].ships);
    CHECK_FALSE(chunks[1].ships);
    CHECK(chunks[1].required == std::vector<std::string>{"music"});
    CHECK(assets::chunk_closure(chunks, "bonus") == std::set<std::string>{"base", "music", "bonus"});
    CHECK(assets::chunk_closure(chunks, "music") == std::set<std::string>{"base", "music"});
    CHECK(assets::chunk_closure(chunks, "base") == std::set<std::string>{"base"});
    std::string error;
    CHECK(assets::parse_content_chunks(assets::to_json(chunks), error).has_value());

    for (const char* bad : {R"({})",
                            R"([{"name": "base"}])",
                            R"([{"name": "Bonus"}])",
                            R"([{"name": "a"}, {"name": "a"}])",
                            R"([{"name": "a", "requires": ["b"]}, {"name": "b"}])",
                            R"([{"name": "a", "ships": "yes"}])",
                            R"([{"name": "a", "directories": "levels/"}])"})
    {
        CAPTURE(bad);
        error.clear();
        CHECK_FALSE(assets::parse_content_chunks(nlohmann::json::parse(bad), error).has_value());
        CHECK_FALSE(error.empty());
    }
}

TEST_CASE("content chunks: directories and labels claim assets first, then what a chunk's scenes reach")
{
    const std::vector<assets::content_chunk> chunks = chunks_of(R"([
        {"name": "music", "directories": ["music"]},
        {"name": "bonus", "requires": ["music"], "labels": ["bonus"], "scenes": ["scenes/bonus.scene.json"]}])");
    const std::vector<assets::asset_record> records = {record("music/theme.ogg"),
                                                       record("music/theme.ogg.txt"),
                                                       record("musicbox/box.png"),
                                                       record("props/statue.gltf", {"bonus"}),
                                                       record("scenes/bonus.scene.json"),
                                                       record("textures/gold.png"),
                                                       record("textures/stone.png"),
                                                       record("scenes/main.scene.json"),
                                                       record("engine:/fonts/a.ttf")};
    const std::map<std::string, std::set<std::string>> references = {
        {"scenes/bonus.scene.json", {"textures/gold.png", "music/theme.ogg", "engine:/fonts/a.ttf"}},
        {"scenes/main.scene.json", {"textures/stone.png"}},
    };
    const std::map<std::string, std::string> chunk_of = assets::assign_chunks(records, references, chunks);
    CHECK(chunk_of.at("music/theme.ogg") == "music");
    CHECK(chunk_of.at("musicbox/box.png") == "base");
    CHECK(chunk_of.at("props/statue.gltf") == "bonus");
    CHECK(chunk_of.at("scenes/bonus.scene.json") == "bonus");
    CHECK(chunk_of.at("textures/gold.png") == "bonus");
    CHECK(chunk_of.at("textures/stone.png") == "base");
    CHECK(chunk_of.at("engine:/fonts/a.ttf") == "base");
    CHECK(assets::check_chunk_references(references, chunk_of, chunks).empty());

    // The base reaching into the bonus chunk, and the music chunk into the bonus one, are each named.
    std::map<std::string, std::set<std::string>> crossing = references;
    crossing["scenes/main.scene.json"].insert("textures/gold.png");
    crossing["music/theme.ogg"].insert("props/statue.gltf");
    const std::vector<assets::chunk_reference_error> errors =
        assets::check_chunk_references(crossing, chunk_of, chunks);
    REQUIRE(errors.size() == 2);
    CHECK(errors[0].from == "music/theme.ogg");
    CHECK(errors[0].to == "props/statue.gltf");
    CHECK(errors[1].from == "scenes/main.scene.json");
    CHECK(errors[1].from_chunk == "base");
    CHECK(errors[1].to_chunk == "bonus");

    // A script may name the bonus chunk's assets: it asks whether the chunk is mounted before it loads one.
    crossing["scripts/door.lua"].insert("textures/gold.png");
    std::map<std::string, std::string> with_script = chunk_of;
    with_script["scripts/door.lua"] = "base";
    CHECK(assets::check_chunk_references(crossing, with_script, chunks).size() == 3);
    CHECK(assets::check_chunk_references(crossing, with_script, chunks, {"scripts/door.lua"}).size() == 2);

    CHECK(assets::chunk_root("out/content", "bonus") == std::filesystem::path{"out/content.bonus"});
    CHECK(assets::chunk_root("out/content.apak", "bonus") == std::filesystem::path{"out/content.bonus.apak"});
    CHECK(assets::chunk_root("out/content", "base") == std::filesystem::path{"out/content"});
}

TEST_CASE("cook: a project's chunks cook into content roots of their own, loose or archived")
{
    tests::temporary_directory source;
    source.write_file("project.json", R"({"format": "alphaengine.project", "version": 1, "name": "Chunks",
        "chunks": [{"name": "bonus", "ships": false, "scenes": ["scenes/bonus.ui.json"]}]})");
    source.write_file("content/scripts/main.lua", "return {}\n");
    source.write_file("content/scripts/bonus.lua", "return {}\n");
    source.write_file("content/scenes/bonus.ui.json",
                      R"({"format": "alphaengine.ui", "version": 1, "script": "scripts/bonus.lua", "widgets": []})");
    for (const bool archive : {false, true})
    {
        CAPTURE(archive);
        tests::temporary_directory output;
        assets::cook_report report;
        {
            const tests::scoped_log_level quiet{core::logging::verbosity::fatal};
            REQUIRE(
                assets::cook_project(source.path(), output.path(), &report, assets::cook_options{.archive = archive}));
        }
        CHECK(report.ok());
        if (archive)
        {
            CHECK(std::filesystem::exists(output.path() / "content.apak"));
            CHECK(std::filesystem::exists(output.path() / "content.bonus.apak"));
            CHECK_FALSE(std::filesystem::exists(output.path() / "content.bonus"));
            const core::archive_mount bonus{output.path() / "content.bonus.apak"};
            CHECK(bonus.exists("scripts/bonus.lua"));
            CHECK(bonus.exists("asset_manifest.json"));
            continue;
        }
        CHECK(manifest_paths(output.path() / "content") == std::set<std::string>{"scripts/main.lua"});
        CHECK(manifest_paths(output.path() / "content.bonus") ==
              std::set<std::string>{"scenes/bonus.ui.json", "scripts/bonus.lua"});
        CHECK(std::filesystem::exists(output.path() / "content.bonus/scripts/bonus.lua"));
        CHECK_FALSE(std::filesystem::exists(output.path() / "content/scripts/bonus.lua"));
        // The cooked project keeps its chunks, by which the engine mounts them.
        const nlohmann::json project = nlohmann::json::parse(tests::read_file(output.path() / "project.json"));
        CHECK(project["chunks"][0]["name"] == "bonus");
    }
}

TEST_CASE("cook: a reference into a chunk the referencing asset's chunk does not require fails the cook, naming both")
{
    tests::temporary_directory source;
    source.write_file("project.json", R"({"format": "alphaengine.project", "version": 1, "name": "Chunks",
        "chunks": [{"name": "bonus", "directories": ["bonus/"]}]})");
    source.write_file("content/bonus/secret.lua", "return {}\n");
    source.write_file("content/ui/main.ui.json",
                      R"({"format": "alphaengine.ui", "version": 1, "script": "bonus/secret.lua", "widgets": []})");
    // A script may name it: it asks whether the chunk is mounted first.
    source.write_file("content/scripts/main.lua",
                      "if content.is_mounted('bonus') then node:add_script('bonus/secret.lua') end\n");
    tests::temporary_directory output;
    assets::cook_report report;
    {
        const tests::scoped_log_level quiet{core::logging::verbosity::fatal};
        CHECK_FALSE(assets::cook_project(source.path(), output.path(), &report));
    }
    CHECK(report.failed == std::vector<std::string>{"ui/main.ui.json"});
}
