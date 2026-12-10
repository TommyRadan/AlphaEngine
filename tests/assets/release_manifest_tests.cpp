// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cstddef>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include <assets/cook.hpp>
#include <assets/release_manifest.hpp>
#include <core/log.hpp>
#include <core/os/os.hpp>
#include <core/sha256.hpp>
#include <core/vfs/archive.hpp>
#include <tests/support/test_support.hpp>

namespace
{
    std::optional<assets::release_manifest> read_release(const std::filesystem::path& output)
    {
        std::string error;
        return assets::parse_release_manifest(tests::read_file(output / "release_manifest.json"), error);
    }

    // A project of two chunks, the bonus one a directory of its own.
    void write_project(const tests::temporary_directory& source)
    {
        source.write_file("project.json", R"({"format": "alphaengine.project", "version": 1, "name": "Released",
            "content_version": "1.4.0", "chunks": [{"name": "bonus", "ships": false, "directories": ["bonus/"]}]})");
        source.write_file("content/scripts/main.lua", "return {}\n");
        source.write_file("content/bonus/level.lua", "return { bonus = true }\n");
    }
} // namespace

TEST_CASE("release manifest: a content version stands in a file name, and the manifest reads back as written")
{
    CHECK(assets::valid_content_version("1.2.0"));
    CHECK(assets::valid_content_version("2026-12_rc.1"));
    CHECK_FALSE(assets::valid_content_version(""));
    CHECK_FALSE(assets::valid_content_version("1/2"));
    CHECK_FALSE(assets::valid_content_version("a b"));
    CHECK_FALSE(assets::valid_content_version(std::string(65, '1')));

    assets::release_manifest manifest;
    manifest.content_version = "3";
    manifest.chunks["base"]["a.txt"] = {5, std::string(64, 'a')};
    manifest.chunks["bonus"]["b/c.txt"] = {0, std::string(64, '0')};
    std::string error;
    const std::optional<assets::release_manifest> read =
        assets::parse_release_manifest(assets::to_json_text(manifest), error);
    REQUIRE(read.has_value());
    CHECK(*read == manifest);

    CHECK_FALSE(assets::parse_release_manifest("{}", error).has_value());
    CHECK_FALSE(assets::parse_release_manifest(
                    R"({"format": "alphaengine.release", "version": 1, "chunks": {"base": {"a": {"size": 1}}}})", error)
                    .has_value());
    CHECK(error.find("'a'") != std::string::npos);
}

TEST_CASE("cook: the release manifest lists every cooked file of each chunk with its size and hash, loose or archived")
{
    tests::temporary_directory source;
    write_project(source);
    std::optional<assets::release_manifest> loose;
    for (const bool archive : {false, true})
    {
        CAPTURE(archive);
        tests::temporary_directory output;
        {
            const tests::scoped_log_level quiet{core::logging::verbosity::fatal};
            REQUIRE(
                assets::cook_project(source.path(), output.path(), nullptr, assets::cook_options{.archive = archive}));
        }
        const std::optional<assets::release_manifest> release = read_release(output.path());
        REQUIRE(release.has_value());
        CHECK(release->content_version == "1.4.0");
        REQUIRE(release->chunks.size() == 2);
        const auto& base = release->chunks.at("base");
        const auto& bonus = release->chunks.at("bonus");
        CHECK(base.contains("scripts/main.lua"));
        CHECK(base.contains("asset_manifest.json"));
        CHECK_FALSE(base.contains("bonus/level.lua"));
        CHECK(bonus.contains("bonus/level.lua"));
        CHECK(bonus.contains("asset_manifest.json"));
        if (!archive)
        {
            // Each loose file as it is on disk.
            for (const auto& [chunk, root] : {std::pair{"base", "content"}, std::pair{"bonus", "content.bonus"}})
            {
                for (const auto& [path, entry] : release->chunks.at(chunk))
                {
                    CAPTURE(path);
                    std::vector<std::byte> bytes;
                    REQUIRE(core::os::read_file(output.path() / root / path, bytes));
                    CHECK(entry.size == bytes.size());
                    core::sha256 hash;
                    hash.update(bytes.data(), bytes.size());
                    CHECK(entry.sha256 == core::sha256::to_hex(hash.finish()));
                }
            }
            loose = release;
            continue;
        }
        // The archives hold the same entries the manifest lists, which are the loose cook's.
        for (const auto& [chunk, file] : {std::pair{"base", "content.apak"}, std::pair{"bonus", "content.bonus.apak"}})
        {
            const core::archive_mount mount{output.path() / file};
            REQUIRE(mount.valid());
            const auto& listed = release->chunks.at(chunk);
            CHECK(mount.entries().size() == listed.size());
            for (const auto& [path, entry] : mount.entries())
            {
                CAPTURE(path);
                REQUIRE(listed.contains(path));
                CHECK(listed.at(path).size == entry.size);
            }
        }
        REQUIRE(loose.has_value());
        CHECK(release->chunks == loose->chunks);
    }
}

TEST_CASE("cook: a project whose content version cannot stand in a file name does not cook")
{
    tests::temporary_directory source;
    source.write_file("project.json",
                      R"({"format": "alphaengine.project", "version": 1, "name": "Bad", "content_version": "1/2"})");
    source.write_file("content/scripts/main.lua", "return {}\n");
    tests::temporary_directory output;
    const tests::scoped_log_level quiet{core::logging::verbosity::fatal};
    CHECK_FALSE(assets::cook_project(source.path(), output.path(), nullptr, assets::cook_options{}));
    CHECK_FALSE(std::filesystem::exists(output.path() / "release_manifest.json"));
}
