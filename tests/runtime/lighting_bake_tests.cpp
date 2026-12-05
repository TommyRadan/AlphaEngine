// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cstddef>
#include <cstring>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#include <nlohmann/json.hpp>

#include <assets/asset_database.hpp>
#include <core/log.hpp>
#include <core/math/vec4.hpp>
#include <core/os/os.hpp>
#include <core/vfs/vfs.hpp>
#include <runtime/components/mesh_component.hpp>
#include <runtime/lighting_bake.hpp>
#include <runtime/node.hpp>
#include <runtime/scene.hpp>
#include <runtime/staged_files.hpp>
#include <tests/support/test_support.hpp>

TEST_CASE("lighting bake: a mesh's model is found by its canonical key, under "
          "a relative content root too")
{
    tests::temporary_directory directory;
    directory.write_file("Models/Crate.gltf", "{}");
    // The relative root is the directory's name, from its parent as the
    // current directory, so it is relative whatever drive each lies on.
    const std::filesystem::path previous = std::filesystem::current_path();
    struct restore_directory
    {
        std::filesystem::path path;
        ~restore_directory()
        {
            std::error_code ignored;
            std::filesystem::current_path(path, ignored);
        }
    } restore{previous};
    for (const bool relative : {false, true})
    {
        std::filesystem::path root = directory.path();
        if (relative)
        {
            std::filesystem::current_path(directory.path().parent_path());
            root = directory.path().filename();
        }
        REQUIRE(core::default_vfs().mount_count() == 0);
        core::default_vfs().mount_directory(root);
        assets::asset_database database{root};
        database.scan();
        const runtime::model_index models{database};
        const std::string key =
            "gltf:" + core::default_vfs().canonical_key(core::os::utf8_path(std::string{"Models/Crate.gltf"})) +
            "#mesh0/prim0";
        const assets::asset_record* record = models.find(key);
        const std::string wrong =
            "gltf:" + core::os::path_to_utf8(directory.path() / "Models/Other.gltf") + "#mesh0/prim0";
        const assets::asset_record* none = models.find(wrong);
        const assets::asset_record* not_a_model = models.find("box:1,1,1");
        core::default_vfs().unmount_all();
        REQUIRE(record != nullptr);
        CHECK(record->path == "Models/Crate.gltf");
        CHECK(none == nullptr);
        CHECK(not_a_model == nullptr);
    }
}

namespace
{
    std::vector<std::byte> bytes_of(std::string_view text)
    {
        std::vector<std::byte> bytes(text.size());
        std::memcpy(bytes.data(), text.data(), text.size());
        return bytes;
    }

    std::string text_of(const std::filesystem::path& file)
    {
        std::string text;
        REQUIRE(core::os::read_text_file(file, text));
        return text;
    }
} // namespace

TEST_CASE("lighting bake: staged files replace their targets, and a failure "
          "leaves every target as it was")
{
    tests::temporary_directory directory;
    const std::filesystem::path a = directory.write_file("a.page", "old a");
    const std::filesystem::path b = directory.write_file("b.page", "old b");
    const std::filesystem::path c = directory.path() / "c.page";
    const std::vector<std::filesystem::path> targets{a, b, c};
    const std::vector<std::vector<std::byte>> contents{bytes_of("new a"), bytes_of("new b"), bytes_of("new c")};
    std::string error;

    SUBCASE("a swap puts every new file in place, and a commit drops what it kept")
    {
        runtime::staged_files staged;
        REQUIRE(staged.stage(targets, contents, error));
        REQUIRE(staged.swap(error));
        CHECK(text_of(a) == "new a");
        CHECK(text_of(c) == "new c");
        CHECK(staged.created() == std::vector<std::filesystem::path>{c});
        staged.commit();
        CHECK_FALSE(std::filesystem::exists(directory.path() / "a.page.old"));
        CHECK_FALSE(std::filesystem::exists(directory.path() / "a.page.new"));
    }
    SUBCASE("a write that fails touches no target")
    {
        // A directory where the second new file goes.
        std::filesystem::create_directories(directory.path() / "b.page.new" / "inside");
        runtime::staged_files staged;
        CHECK_FALSE(staged.stage(targets, contents, error));
        CHECK_FALSE(error.empty());
        CHECK(text_of(a) == "old a");
        CHECK(text_of(b) == "old b");
        CHECK_FALSE(std::filesystem::exists(c));
        CHECK_FALSE(std::filesystem::exists(directory.path() / "a.page.new"));
    }
    SUBCASE("a move that fails puts back the targets before it and leaves those "
            "after it alone")
    {
        // A full directory where the second target would be kept aside.
        std::filesystem::create_directories(directory.path() / "b.page.old" / "inside");
        runtime::staged_files staged;
        REQUIRE(staged.stage(targets, contents, error));
        CHECK_FALSE(staged.swap(error));
        CHECK(text_of(a) == "old a");
        CHECK(text_of(b) == "old b");
        CHECK_FALSE(std::filesystem::exists(c));
        CHECK_FALSE(std::filesystem::exists(directory.path() / "a.page.old"));
        CHECK_FALSE(std::filesystem::exists(directory.path() / "a.page.new"));
        CHECK_FALSE(std::filesystem::exists(directory.path() / "b.page.new"));
        CHECK_FALSE(std::filesystem::exists(directory.path() / "c.page.new"));
    }
    SUBCASE("a swap put back after it succeeded restores the old files and "
            "removes the new names")
    {
        runtime::staged_files staged;
        REQUIRE(staged.stage(targets, contents, error));
        REQUIRE(staged.swap(error));
        CHECK(staged.put_back(error));
        CHECK(text_of(a) == "old a");
        CHECK(text_of(b) == "old b");
        CHECK_FALSE(std::filesystem::exists(c));
    }
    SUBCASE("staged files dropped before their commit put back what they did")
    {
        {
            runtime::staged_files staged;
            REQUIRE(staged.stage(targets, contents, error));
            REQUIRE(staged.swap(error));
        }
        CHECK(text_of(a) == "old a");
        CHECK(text_of(b) == "old b");
        CHECK_FALSE(std::filesystem::exists(c));
        CHECK_FALSE(std::filesystem::exists(directory.path() / "a.page.old"));
    }
    SUBCASE("a second swap changes nothing, so the old files can still be put back")
    {
        runtime::staged_files staged;
        REQUIRE(staged.stage(targets, contents, error));
        REQUIRE(staged.swap(error));
        REQUIRE(staged.swap(error));
        CHECK(text_of(a) == "new a");
        CHECK(text_of(directory.path() / "a.page.old") == "old a");
        CHECK(staged.put_back(error));
        CHECK(text_of(a) == "old a");
        CHECK(text_of(b) == "old b");
        CHECK_FALSE(std::filesystem::exists(c));
    }
    SUBCASE("a second stage puts back what the first did")
    {
        runtime::staged_files staged;
        REQUIRE(staged.stage(targets, contents, error));
        REQUIRE(staged.swap(error));
        const std::vector<std::filesystem::path> first{a};
        const std::vector<std::vector<std::byte>> again{bytes_of("newer a")};
        REQUIRE(staged.stage(first, again, error));
        CHECK(text_of(a) == "old a");
        CHECK(text_of(b) == "old b");
        CHECK_FALSE(std::filesystem::exists(c));
        REQUIRE(staged.swap(error));
        staged.commit();
        CHECK(text_of(a) == "newer a");
        CHECK(text_of(b) == "old b");
    }
    SUBCASE("a target that cannot be put back names the file that holds its earlier contents")
    {
        runtime::staged_files staged;
        REQUIRE(staged.stage(targets, contents, error));
        REQUIRE(staged.swap(error));
        // A full directory takes the first target's name.
        std::filesystem::remove(a);
        std::filesystem::create_directories(a / "inside");
        CHECK_FALSE(staged.put_back(error));
        CHECK(error.find(core::os::path_to_utf8(directory.path() / "a.page.old")) != std::string::npos);
        CHECK(error.find("b.page") == std::string::npos);
        CHECK(text_of(directory.path() / "a.page.old") == "old a");
        CHECK(text_of(b) == "old b");
    }
}
