// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <nlohmann/json.hpp>

#include <assets/asset_database.hpp>
#include <assets/content_chunks.hpp>
#include <assets/cook.hpp>
#include <assets/release_manifest.hpp>
#include <core/event_engine.hpp>
#include <core/guid.hpp>
#include <core/log.hpp>
#include <core/vfs/archive.hpp>
#include <core/vfs/vfs.hpp>
#include <runtime/content_chunks.hpp>
#include <tests/support/test_support.hpp>

namespace
{
    constexpr std::string_view k_project = R"({"format": "alphaengine.project", "version": 1, "name": "Chunks",
        "chunks": [{"name": "music", "directories": ["music/"]},
                   {"name": "bonus", "requires": ["music"], "ships": false, "directories": ["bonus/"]}]})";

    // A project of a base, a music and a bonus chunk, cooked (loose or archived) into @p output.
    void cook_chunked(const tests::temporary_directory& source, const std::filesystem::path& output, bool archive)
    {
        source.write_file("project.json", std::string{k_project});
        source.write_file("content/scripts/main.lua", "return {}\n");
        source.write_file("content/music/theme.lua", "return {}\n");
        source.write_file("content/bonus/level.lua", "return {}\n");
        assets::cook_report report;
        const tests::scoped_log_level quiet{core::logging::verbosity::fatal};
        REQUIRE(assets::cook_project(source.path(), output, &report, assets::cook_options{.archive = archive}));
    }

    std::vector<assets::content_chunk> project_chunks()
    {
        std::string error;
        return assets::parse_content_chunks(nlohmann::json::parse(k_project)["chunks"], error).value();
    }

    // Owns the chunks it is given.
    struct listed_entitlements final : runtime::content_entitlements
    {
        std::vector<std::string> owned;

        bool owns(std::string_view name) const override
        {
            for (const std::string& chunk : owned)
            {
                if (chunk == name)
                {
                    return true;
                }
            }
            return false;
        }
    };
} // namespace

TEST_CASE("content chunks: the installed chunks mount above the content root with their assets, in either form")
{
    for (const bool archive : {false, true})
    {
        CAPTURE(archive);
        tests::temporary_directory source;
        tests::temporary_directory output;
        cook_chunked(source, output.path(), archive);
        const std::filesystem::path content = output.path() / (archive ? "content.apak" : "content");

        core::vfs files;
        if (archive)
        {
            files.mount(std::make_unique<core::archive_mount>(content));
        }
        else
        {
            files.mount_directory(content, {}, false);
        }
        assets::asset_database database{content, false};
        core::event_bus events;
        std::vector<std::string> heard;
        auto listening = events.subscribe<runtime::chunk_mounted>([&](const runtime::chunk_mounted& event)
                                                                  { heard.push_back(event.name); });
        const tests::scoped_log_level quiet{core::logging::verbosity::fatal};
        database.scan();
        CHECK(database.find("bonus/level.lua") == nullptr);

        runtime::content_chunks chunks;
        chunks.configure(project_chunks(), content, false, &files, &database, &events);
        REQUIRE(chunks.chunks().size() == 2);
        CHECK(chunks.is_installed("music"));
        CHECK(chunks.is_installed("bonus"));
        CHECK_FALSE(chunks.chunks()[1].ships);

        // The bonus chunk is not owned: only the music chunk mounts at start.
        listed_entitlements entitlements;
        entitlements.owned = {"music"};
        chunks.set_entitlements(&entitlements);
        chunks.mount_installed();
        CHECK(chunks.is_mounted("music"));
        CHECK_FALSE(chunks.is_mounted("bonus"));
        CHECK(files.exists("music/theme.lua"));
        CHECK_FALSE(files.exists("bonus/level.lua"));
        CHECK(database.find("music/theme.lua") != nullptr);
        std::string error;
        CHECK_FALSE(chunks.mount("bonus", &error));
        CHECK(error.find("not owned") != std::string::npos);

        // Bought while playing: it mounts, its files and assets read and the event says so.
        entitlements.owned.push_back("bonus");
        heard.clear();
        CHECK(chunks.mount("bonus", &error));
        CHECK(chunks.is_mounted("bonus"));
        CHECK(files.exists("bonus/level.lua"));
        CHECK(database.find("bonus/level.lua") != nullptr);
        CHECK(heard == std::vector<std::string>{"bonus"});
        // A rescan keeps what the chunks added.
        database.scan();
        CHECK(database.find("bonus/level.lua") != nullptr);
        CHECK(chunks.mount("bonus"));
        CHECK(heard.size() == 1);
        CHECK_FALSE(chunks.mount("missing", &error));
    }
}

TEST_CASE("content chunks: a chunk not installed, or whose requirement is not mounted, is refused until it is")
{
    tests::temporary_directory source;
    tests::temporary_directory output;
    cook_chunked(source, output.path(), false);
    // The music chunk is downloaded later: kept aside until then.
    std::filesystem::rename(output.path() / "content.music", output.path() / "downloading");
    const std::filesystem::path content = output.path() / "content";

    core::vfs files;
    files.mount_directory(content, {}, false);
    assets::asset_database database{content, false};
    const tests::scoped_log_level quiet{core::logging::verbosity::fatal};
    database.scan();
    runtime::content_chunks chunks;
    chunks.configure(project_chunks(), content, false, &files, &database, nullptr);
    CHECK_FALSE(chunks.is_installed("music"));
    CHECK(chunks.is_installed("bonus"));
    chunks.mount_installed();
    CHECK_FALSE(chunks.is_mounted("bonus"));
    std::string error;
    CHECK_FALSE(chunks.mount("music", &error));
    CHECK(error.find("not installed") != std::string::npos);
    CHECK_FALSE(chunks.mount("bonus", &error));
    CHECK(error.find("requires 'music'") != std::string::npos);

    // Once it is there it is installed, with no restart, and the chunk that needs it mounts after it.
    std::filesystem::rename(output.path() / "downloading", output.path() / "content.music");
    CHECK(chunks.is_installed("music"));
    CHECK(chunks.chunks()[0].installed);
    CHECK(chunks.mount("music"));
    CHECK(chunks.mount("bonus"));
    CHECK(files.exists("bonus/level.lua"));
}

TEST_CASE("content chunks: over loose content every chunk is installed and mounted")
{
    tests::temporary_directory directory;
    runtime::content_chunks chunks;
    chunks.configure(project_chunks(), directory.path(), true, nullptr, nullptr, nullptr);
    CHECK(chunks.is_installed("bonus"));
    CHECK(chunks.is_mounted("bonus"));
    CHECK(chunks.is_owned("bonus"));
    CHECK(chunks.mount("bonus"));
}

namespace
{
    // Cooks the project in @p source at @p version, archived, into @p output, against @p against when given.
    assets::release_manifest cook_release(const tests::temporary_directory& source,
                                          const std::filesystem::path& output,
                                          const char* version,
                                          const std::optional<assets::release_manifest>& against)
    {
        source.write_file("project.json",
                          std::string{R"({"format": "alphaengine.project", "version": 1, "name": "Patched",
            "content_version": ")"} +
                              version +
                              R"(", "chunks": [{"name": "bonus", "ships": false, "directories": ["bonus/"]}]})");
        assets::cook_options options;
        options.archive = true;
        options.patch_against = against;
        {
            const tests::scoped_log_level quiet{core::logging::verbosity::fatal};
            REQUIRE(assets::cook_project(source.path(), output, nullptr, options));
        }
        std::string error;
        return assets::parse_release_manifest(tests::read_file(output / "release_manifest.json"), error).value();
    }

    std::string read_text(const core::vfs& files, const char* path)
    {
        std::string text;
        files.read_text_file(path, text);
        return text;
    }
} // namespace

TEST_CASE("content patches: the base's patches mount in version order, a removed asset is gone, and a stray is refused")
{
    tests::temporary_directory source;
    source.write_file("content/scripts/door.lua", "return 1\n");
    source.write_file("content/scripts/old.lua", "return 'old'\n");
    source.write_file("content/bonus/level.lua", "return 'bonus 1'\n");
    tests::temporary_directory installed;
    const assets::release_manifest one = cook_release(source, installed.path(), "1", std::nullopt);

    // The release as installed, before any patch, knows the old script by path and GUID.
    const std::filesystem::path content = installed.path() / "content.apak";
    std::optional<core::guid> old_guid;
    {
        assets::asset_database released{content, false};
        released.scan();
        REQUIRE(released.find("scripts/old.lua") != nullptr);
        old_guid = released.find("scripts/old.lua")->guid;
    }

    source.write_file("content/scripts/door.lua", "return 2\n");
    source.write_file("content/bonus/level.lua", "return 'bonus 2'\n");
    std::filesystem::remove(source.path() / "content/scripts/old.lua");
    std::filesystem::remove(source.path() / "content/scripts/old.lua.meta");
    tests::temporary_directory second;
    const assets::release_manifest two = cook_release(source, second.path(), "2", one);
    source.write_file("content/scripts/door.lua", "return 3\n");
    tests::temporary_directory third;
    cook_release(source, third.path(), "3", two);

    // The patches downloaded beside the release, and one cooked for another release.
    for (const auto& [from, name] : {std::pair{second.path(), "content.patch.2.apak"},
                                     std::pair{second.path(), "content.bonus.patch.2.apak"},
                                     std::pair{third.path(), "content.patch.3.apak"}})
    {
        std::filesystem::copy_file(from / name, installed.path() / name);
    }
    {
        core::archive_writer stray;
        std::string error;
        REQUIRE(stray.open(installed.path() / "content.patch.9.apak", error));
        const std::string manifest =
            R"({"format": "alphaengine.asset_manifest", "version": 1, "assets": [],
                "patch": {"content_version": "9", "base_version": "8", "chunk": "base"}})";
        REQUIRE(stray.add("asset_manifest.json", manifest.data(), manifest.size(), error));
        REQUIRE(stray.finish(error));
    }

    core::vfs files;
    files.mount(std::make_unique<core::archive_mount>(content));
    runtime::content_chunks chunks;
    {
        const tests::scoped_log_level quiet{core::logging::verbosity::fatal};
        CHECK(chunks.patch_base(content, "", false, files) == "3");
    }
    CHECK(chunks.version() == "3");
    CHECK(runtime::content_version() == "3");
    REQUIRE(chunks.top_base_patch().has_value());
    CHECK(chunks.top_base_patch()->filename() == "content.patch.3.apak");
    // The release, the patch to 2 and the patch to 3: not the stray.
    CHECK(files.mount_count() == 3);
    CHECK(read_text(files, "scripts/door.lua") == "return 3\n");
    CHECK_FALSE(files.exists("scripts/old.lua"));

    assets::asset_database database{content, false};
    database.set_manifest_source(content, *chunks.top_base_patch());
    database.scan();
    CHECK(database.cooked());
    CHECK(database.find("scripts/door.lua") != nullptr);
    CHECK(database.find("scripts/old.lua") == nullptr);
    CHECK(database.find(*old_guid) == nullptr);

    // The bonus chunk's patch mounts above it as it mounts.
    std::string error;
    const std::vector<assets::content_chunk> project =
        assets::parse_content_chunks(nlohmann::json::parse(R"([{"name": "bonus", "ships": false}])"), error).value();
    chunks.configure(project, content, false, &files, &database, nullptr);
    {
        const tests::scoped_log_level quiet{core::logging::verbosity::fatal};
        REQUIRE(chunks.mount("bonus"));
    }
    CHECK(read_text(files, "bonus/level.lua") == "return 'bonus 2'\n");
    CHECK(database.find("bonus/level.lua") != nullptr);
}

TEST_CASE("content patches: loose content mounts none and reports the project's version")
{
    tests::temporary_directory content;
    content.write_file("scripts/main.lua", "return {}\n");
    content.write_file("content.patch.2.apak", "not even an archive");
    core::vfs files;
    files.mount_directory(content.path(), {}, false);
    runtime::content_chunks chunks;
    CHECK(chunks.patch_base(content.path(), "1.0", true, files) == "1.0");
    CHECK_FALSE(chunks.top_base_patch().has_value());
    CHECK(files.mount_count() == 1);
}
