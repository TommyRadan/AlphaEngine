// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include <assets/asset_database.hpp>
#include <assets/cook.hpp>
#include <assets/png_encode.hpp>
#include <assets/release_manifest.hpp>
#include <core/log.hpp>
#include <core/os/os.hpp>
#include <core/vfs/archive.hpp>
#include <tests/support/test_support.hpp>

namespace
{
    // A 4x4 texture of one colour.
    void write_texture(const tests::temporary_directory& source, std::uint8_t shade)
    {
        std::vector<std::uint8_t> pixels(4 * 4 * 4, shade);
        const std::vector<std::uint8_t> png = assets::encode_png_rgba8(pixels.data(), 4, 4);
        std::filesystem::create_directories(source.path() / "content/textures");
        REQUIRE(core::os::write_file(source.path() / "content/textures/wall.png", png.data(), png.size()));
    }

    void set_version(const tests::temporary_directory& source, const char* version)
    {
        source.write_file("project.json",
                          std::string{R"({"format": "alphaengine.project", "version": 1, "name": "Patched",
            "content_version": ")"} +
                              version + R"("})");
    }

    assets::release_manifest cook(const tests::temporary_directory& source,
                                  const std::filesystem::path& output,
                                  const std::optional<assets::release_manifest>& against = std::nullopt,
                                  bool archive = false)
    {
        assets::cook_options options;
        options.archive = archive;
        options.patch_against = against;
        {
            const tests::scoped_log_level quiet{core::logging::verbosity::fatal};
            REQUIRE(assets::cook_project(source.path(), output, nullptr, options));
        }
        std::string error;
        std::optional<assets::release_manifest> release =
            assets::parse_release_manifest(tests::read_file(output / "release_manifest.json"), error);
        REQUIRE(release.has_value());
        return *release;
    }

    std::set<std::string> entry_paths(const core::archive_mount& mount)
    {
        std::set<std::string> paths;
        for (const auto& [path, entry] : mount.entries())
        {
            paths.insert(path);
        }
        return paths;
    }

    std::set<std::string> removed_paths(const core::archive_mount& mount)
    {
        return {mount.removed().begin(), mount.removed().end()};
    }
} // namespace

TEST_CASE("cook: a patch after a texture change, a script change and a deletion holds those and the manifest alone")
{
    tests::temporary_directory source;
    set_version(source, "1.0");
    write_texture(source, 40);
    source.write_file("content/scripts/door.lua", "return { speed = 1 }\n");
    source.write_file("content/scripts/old.lua", "return {}\n");
    source.write_file("content/scripts/kept.lua", "return { kept = true }\n");
    tests::temporary_directory first;
    const assets::release_manifest released = cook(source, first.path());
    CHECK(released.content_version == "1.0");
    CHECK(released.chunks.at("base").contains("scripts/old.lua"));
    // The first release cooked no patch.
    CHECK_FALSE(std::filesystem::exists(first.path() / "content.patch.1.0.apak"));

    set_version(source, "1.1");
    write_texture(source, 200);
    source.write_file("content/scripts/door.lua", "return { speed = 2 }\n");
    std::filesystem::remove(source.path() / "content/scripts/old.lua");
    std::filesystem::remove(source.path() / "content/scripts/old.lua.meta");
    tests::temporary_directory second;
    const assets::release_manifest patched = cook(source, second.path(), released);
    CHECK(patched.content_version == "1.1");

    const std::filesystem::path archive = second.path() / "content.patch.1.1.apak";
    REQUIRE(std::filesystem::exists(archive));
    const core::archive_mount patch{archive};
    REQUIRE(patch.valid());
    // The texture's cooked file, the script and the asset manifest; the deleted script as removed.
    std::set<std::string> expected{"asset_manifest.json", "scripts/door.lua"};
    for (const auto& [path, entry] : patched.chunks.at("base"))
    {
        if (path.ends_with(".ktx2"))
        {
            expected.insert(path);
        }
    }
    CHECK(expected.size() == 3);
    CHECK(entry_paths(patch) == expected);
    CHECK(removed_paths(patch) == std::set<std::string>{"scripts/old.lua"});

    // The patch's manifest names the version it makes and the one it applies to, and is the new release's otherwise.
    std::vector<std::byte> bytes;
    std::string error;
    REQUIRE(patch.read("asset_manifest.json", bytes, error));
    const std::string manifest_text{reinterpret_cast<const char*>(bytes.data()), bytes.size()};
    const std::optional<assets::content_patch_info> info = assets::read_content_patch_info(manifest_text);
    REQUIRE(info.has_value());
    CHECK(*info == assets::content_patch_info{"1.1", "1.0", "base"});
    CHECK_FALSE(assets::read_content_patch_info(tests::read_file(second.path() / "content/asset_manifest.json")));
}

TEST_CASE("cook: patches chain, each cooked against the release the one before made, a chunk as released patched to "
          "the new version by its manifest alone")
{
    tests::temporary_directory source;
    source.write_file("content/scripts/a.lua", "return 1\n");
    source.write_file("content/bonus/b.lua", "return 2\n");
    const auto project = [&](const char* version)
    {
        source.write_file("project.json",
                          std::string{R"({"format": "alphaengine.project", "version": 1, "name": "Chained",
            "content_version": ")"} +
                              version +
                              R"(", "chunks": [{"name": "bonus", "ships": false, "directories": ["bonus/"]}]})");
    };
    project("1");
    tests::temporary_directory first;
    const assets::release_manifest one = cook(source, first.path());

    project("2");
    source.write_file("content/bonus/b.lua", "return 3\n");
    tests::temporary_directory second;
    const assets::release_manifest two = cook(source, second.path(), one, true);
    // Only the bonus chunk's files changed; the base's patch moves it to version 2 by its manifest alone.
    const core::archive_mount base_manifest_only{second.path() / "content.patch.2.apak"};
    CHECK(entry_paths(base_manifest_only) == std::set<std::string>{"asset_manifest.json"});
    CHECK(removed_paths(base_manifest_only).empty());
    REQUIRE(std::filesystem::exists(second.path() / "content.bonus.patch.2.apak"));
    const core::archive_mount bonus_patch{second.path() / "content.bonus.patch.2.apak"};
    CHECK(entry_paths(bonus_patch) == std::set<std::string>{"asset_manifest.json", "bonus/b.lua"});

    project("3");
    source.write_file("content/scripts/a.lua", "return 4\n");
    tests::temporary_directory third;
    cook(source, third.path(), two);
    const core::archive_mount base_patch{third.path() / "content.patch.3.apak"};
    REQUIRE(base_patch.valid());
    std::vector<std::byte> bytes;
    std::string error;
    REQUIRE(base_patch.read("asset_manifest.json", bytes, error));
    const std::optional<assets::content_patch_info> info =
        assets::read_content_patch_info(std::string{reinterpret_cast<const char*>(bytes.data()), bytes.size()});
    REQUIRE(info.has_value());
    CHECK(info->base_version == "2");
    CHECK(info->content_version == "3");
    const core::archive_mount bonus_manifest_only{third.path() / "content.bonus.patch.3.apak"};
    CHECK(entry_paths(bonus_manifest_only) == std::set<std::string>{"asset_manifest.json"});
}

TEST_CASE("cook: a patch needs a content version of its own and one in the release it is cooked against")
{
    tests::temporary_directory source;
    source.write_file("content/scripts/a.lua", "return 1\n");
    assets::release_manifest release;
    release.content_version = "1";
    for (const char* version : {"", "1"})
    {
        CAPTURE(version);
        source.write_file("project.json",
                          std::string{R"({"format": "alphaengine.project", "version": 1, "name": "Bad")"} +
                              (*version != '\0' ? std::string{R"(, "content_version": ")"} + version + "\"" : "") +
                              "}");
        tests::temporary_directory output;
        assets::cook_options options;
        options.patch_against = release;
        const tests::scoped_log_level quiet{core::logging::verbosity::fatal};
        CHECK_FALSE(assets::cook_project(source.path(), output.path(), nullptr, options));
    }
    CHECK(assets::patch_archive_name("base", "1.2") == "content.patch.1.2.apak");
    CHECK(assets::patch_archive_name("bonus", "1.2") == "content.bonus.patch.1.2.apak");
}
