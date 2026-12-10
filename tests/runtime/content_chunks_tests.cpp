// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <nlohmann/json.hpp>

#include <assets/asset_database.hpp>
#include <assets/content_chunks.hpp>
#include <assets/cook.hpp>
#include <core/event_engine.hpp>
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
