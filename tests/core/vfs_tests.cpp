// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include <core/os/os.hpp>
#include <core/vfs/archive.hpp>
#include <core/vfs/byte_source.hpp>
#include <core/vfs/directory_mount.hpp>
#include <core/vfs/vfs.hpp>
#include <tests/support/test_support.hpp>

namespace
{
    std::string text_of(const std::vector<std::byte>& bytes)
    {
        return {reinterpret_cast<const char*>(bytes.data()), bytes.size()};
    }
} // namespace

TEST_CASE("vfs: a range read returns exactly the bytes asked for, and fails past the end")
{
    const tests::temporary_directory directory;
    directory.write_file("data/numbers.txt", "0123456789");
    core::vfs files;
    files.mount(std::make_unique<core::directory_mount>(directory.path()));

    std::vector<std::byte> bytes;
    CHECK(files.read_file_range("data/numbers.txt", 3, 4, bytes));
    CHECK(text_of(bytes) == "3456");
    CHECK(files.read_file_range("data/numbers.txt", 10, 0, bytes));
    CHECK(bytes.empty());
    std::string error;
    CHECK_FALSE(files.read_file_range("data/numbers.txt", 8, 3, bytes, &error));
    CHECK(bytes.empty());
    CHECK_FALSE(error.empty());
    CHECK(files.file_size("data/numbers.txt") == 10);
    CHECK_FALSE(files.file_size("data/missing.txt").has_value());

    // An absolute path bypasses the mounts.
    CHECK(files.read_file_range(directory.path() / "data/numbers.txt", 0, 2, bytes));
    CHECK(text_of(bytes) == "01");
}

TEST_CASE("vfs: an archive holds every file of a directory and reads them, whole or by range")
{
    const tests::temporary_directory source;
    source.write_file("textures/wood.txt", "grain");
    source.write_file("scenes/main.scene.json", "{}");
    source.write_file("empty.txt", "");
    const tests::temporary_directory output;
    const std::filesystem::path archive = output.path() / "content.apak";
    std::string error;
    REQUIRE(core::write_archive_from_directory(source.path(), archive, error));

    auto mount = std::make_unique<core::archive_mount>(archive);
    REQUIRE(mount->valid());
    CHECK(mount->entries().size() == 3);
    for (const auto& [path, entry] : mount->entries())
    {
        CHECK(entry.offset % core::archive_alignment == 0);
    }
    CHECK(mount->native_path("textures/wood.txt").empty());

    core::vfs files;
    files.mount(std::move(mount));
    std::vector<std::byte> bytes;
    CHECK(files.exists("textures/wood.txt"));
    CHECK(files.read_file("textures/wood.txt", bytes));
    CHECK(text_of(bytes) == "grain");
    CHECK(files.read_file("textures/../scenes/main.scene.json", bytes));
    CHECK(text_of(bytes) == "{}");
    CHECK(files.read_file("empty.txt", bytes));
    CHECK(bytes.empty());
    CHECK(files.read_file_range("textures/wood.txt", 1, 3, bytes));
    CHECK(text_of(bytes) == "rai");
    CHECK_FALSE(files.read_file_range("textures/wood.txt", 2, 4, bytes));
    CHECK(files.file_size("textures/wood.txt") == 5);
    CHECK_FALSE(files.exists("textures/stone.txt"));
    CHECK(files.last_write_time("textures/wood.txt").has_value());
}

TEST_CASE("vfs: an archive writer refuses a path twice, and one outside the archive")
{
    const tests::temporary_directory output;
    core::archive_writer writer;
    std::string error;
    REQUIRE(writer.open(output.path() / "a.apak", error));
    CHECK(writer.add("a/b.txt", "x", 1, error));
    CHECK_FALSE(writer.add("a/./b.txt", "y", 1, error));
    CHECK_FALSE(writer.add("../outside.txt", "z", 1, error));
    CHECK_FALSE(writer.add("", "z", 1, error));
    REQUIRE(writer.finish(error));
    const core::archive_mount mount{output.path() / "a.apak"};
    CHECK(mount.valid());
    CHECK(mount.entries().size() == 1);
}

TEST_CASE("vfs: a file that is not an archive, or a truncated one, mounts as empty")
{
    const tests::temporary_directory directory;
    const tests::scoped_log_level quiet{core::logging::verbosity::fatal};
    const core::archive_mount text{directory.write_file("not.apak", "hello, this is not an archive at all")};
    CHECK_FALSE(text.valid());
    CHECK(text.entries().empty());

    const std::filesystem::path archive = directory.path() / "cut.apak";
    {
        core::archive_writer writer;
        std::string error;
        REQUIRE(writer.open(archive, error));
        REQUIRE(writer.add("file.txt", "0123456789", 10, error));
        REQUIRE(writer.finish(error));
    }
    std::vector<std::byte> bytes;
    REQUIRE(core::os::read_file(archive, bytes));
    bytes.resize(bytes.size() - 4);
    REQUIRE(core::os::write_file(archive, bytes.data(), bytes.size()));
    const core::archive_mount cut{archive};
    CHECK_FALSE(cut.valid());
    CHECK_FALSE(cut.exists("file.txt"));
}

TEST_CASE("vfs: an archive's removed path hides a lower mount's file from reads, lookups and listings")
{
    const tests::temporary_directory base;
    base.write_file("scripts/old.lua", "old");
    base.write_file("scripts/kept.lua", "kept");
    base.write_file("textures/gone.txt", "gone");
    const tests::temporary_directory output;
    const std::filesystem::path patch = output.path() / "content.patch.apak";
    {
        core::archive_writer writer;
        std::string error;
        REQUIRE(writer.open(patch, error));
        REQUIRE(writer.add("scripts/new.lua", "new", 3, error));
        REQUIRE(writer.remove("scripts/old.lua", error));
        REQUIRE(writer.remove("textures/gone.txt", error));
        // A path is an entry or removed, never both.
        CHECK_FALSE(writer.remove("scripts/new.lua", error));
        CHECK_FALSE(writer.add("scripts/old.lua", "x", 1, error));
        CHECK_FALSE(writer.remove("../outside.txt", error));
        REQUIRE(writer.finish(error));
    }
    auto mount = std::make_unique<core::archive_mount>(patch);
    REQUIRE(mount->valid());
    CHECK(mount->entries().size() == 1);
    CHECK(mount->removed() == std::set<std::string, std::less<>>{"scripts/old.lua", "textures/gone.txt"});
    CHECK(mount->removes("scripts/old.lua"));
    CHECK_FALSE(mount->exists("scripts/old.lua"));

    core::vfs files;
    files.mount(std::make_unique<core::directory_mount>(base.path()));
    files.mount(std::move(mount));
    std::vector<std::byte> bytes;
    CHECK_FALSE(files.exists("scripts/old.lua"));
    CHECK_FALSE(files.read_file("scripts/old.lua", bytes));
    CHECK_FALSE(files.read_file_range("scripts/old.lua", 0, 1, bytes));
    CHECK_FALSE(files.file_size("textures/gone.txt").has_value());
    CHECK(files.read_file("scripts/kept.lua", bytes));
    CHECK(text_of(bytes) == "kept");
    CHECK(files.read_file("scripts/new.lua", bytes));
    CHECK(text_of(bytes) == "new");
    CHECK(files.list_directory("scripts") == std::vector<std::string>{"kept.lua", "new.lua"});
    CHECK_FALSE(files.virtual_path(base.path() / "scripts/old.lua").has_value());
    CHECK(files.virtual_path(base.path() / "scripts/kept.lua") == "scripts/kept.lua");

    // A mount above the patch that holds the path again shows it.
    const tests::temporary_directory later;
    later.write_file("scripts/old.lua", "back");
    files.mount(std::make_unique<core::directory_mount>(later.path()));
    CHECK(files.read_file("scripts/old.lua", bytes));
    CHECK(text_of(bytes) == "back");
    CHECK(files.list_directory("scripts") == std::vector<std::string>{"kept.lua", "new.lua", "old.lua"});
}

TEST_CASE("vfs: an archive of the first version, without removed paths, still reads")
{
    const tests::temporary_directory output;
    const std::filesystem::path archive = output.path() / "v1.apak";
    {
        core::archive_writer writer;
        std::string error;
        REQUIRE(writer.open(archive, error));
        REQUIRE(writer.add("file.txt", "0123456789", 10, error));
        REQUIRE(writer.finish(error));
    }
    // The first version's header: version 1, and the fields the second gives the removed paths zero.
    std::vector<std::byte> bytes;
    REQUIRE(core::os::read_file(archive, bytes));
    REQUIRE(bytes.size() > 40);
    bytes[4] = std::byte{1};
    for (const std::size_t i : {12, 13, 14, 15, 32, 33, 34, 35, 36, 37, 38, 39})
    {
        bytes[i] = std::byte{0};
    }
    REQUIRE(core::os::write_file(archive, bytes.data(), bytes.size()));
    const core::archive_mount mount{archive};
    REQUIRE(mount.valid());
    CHECK(mount.removed().empty());
    std::vector<std::byte> read;
    std::string error;
    CHECK(mount.read("file.txt", read, error));
    CHECK(text_of(read) == "0123456789");
}

TEST_CASE("vfs: a prefixed mount serves only its prefix, and an unprefixed mount overrides it by path")
{
    const tests::temporary_directory engine;
    engine.write_file("fonts/face.ttf", "engine face");
    engine.write_file("fonts/other.ttf", "engine other");
    const tests::temporary_directory game;
    game.write_file("fonts/face.ttf", "game face");
    game.write_file("engine/fonts/other.ttf", "game override");
    core::vfs files;
    files.mount_directory(engine.path(), "engine", false);
    files.mount_directory(game.path());

    std::string text;
    CHECK(files.read_text_file("engine:/fonts/face.ttf", text));
    CHECK(text == "engine face");
    CHECK(files.read_text_file("fonts/face.ttf", text));
    CHECK(text == "game face");
    // The game's engine/<path> stands in for the engine's <path>.
    CHECK(files.read_text_file("engine:/fonts/other.ttf", text));
    CHECK(text == "game override");
    // A path without the prefix never reaches the prefixed mount.
    CHECK_FALSE(files.mounted("fonts/other.ttf"));
    CHECK(files.mounted("engine:/fonts/../fonts/face.ttf"));
    CHECK_FALSE(files.exists("engine:/fonts/missing.ttf"));
    CHECK_FALSE(files.exists("engine:/../escape.ttf"));
    CHECK(files.resolve("engine:/fonts/face.ttf") == engine.path() / "fonts/face.ttf");
    CHECK(files.virtual_path(engine.path() / "fonts/face.ttf") == std::optional<std::string>{"engine:/fonts/face.ttf"});
    // Shadowed by the game's override.
    CHECK_FALSE(files.virtual_path(engine.path() / "fonts/other.ttf").has_value());
    CHECK(files.file_size("engine:/fonts/face.ttf") == 11);
}

TEST_CASE("vfs: a write under a prefix goes to a writable mount, never into a read-only prefixed one")
{
    const tests::temporary_directory engine;
    engine.write_file("fonts/face.ttf", "engine face");
    const tests::temporary_directory game;
    core::vfs files;
    files.mount_directory(engine.path(), "engine", false);
    CHECK_FALSE(files.write_text_file("engine:/fonts/face.ttf", "changed"));
    files.mount_directory(game.path());
    CHECK(files.write_text_file("engine:/fonts/face.ttf", "changed"));
    CHECK(core::os::file_exists(game.path() / "engine/fonts/face.ttf"));
    std::string text;
    REQUIRE(core::os::read_text_file(engine.path() / "fonts/face.ttf", text));
    CHECK(text == "engine face");
    CHECK(files.read_text_file("engine:/fonts/face.ttf", text));
    CHECK(text == "changed");
}

TEST_CASE("vfs: a mount prefix is two or more lowercase letters, digits or underscores")
{
    CHECK(core::vfs::valid_prefix("engine"));
    CHECK(core::vfs::valid_prefix("my_game2"));
    CHECK_FALSE(core::vfs::valid_prefix("c"));
    CHECK_FALSE(core::vfs::valid_prefix("Engine"));
    CHECK_FALSE(core::vfs::valid_prefix("en-gine"));
    CHECK_FALSE(core::vfs::valid_prefix(""));
}

TEST_CASE("vfs: a directory lists the files every mount holds there once, and a file is deleted where it is read")
{
    const tests::temporary_directory base;
    base.write_file("objects/a.json", "a");
    base.write_file("objects/b.json", "b");
    base.write_file("objects/deeper/c.json", "c");
    const tests::temporary_directory overlay;
    overlay.write_file("objects/b.json", "b2");
    overlay.write_file("objects/d.json", "d");
    const tests::temporary_directory packed;
    packed.write_file("objects/e.json", "e");
    packed.write_file("objects/deeper/f.json", "f");
    const tests::temporary_directory output;
    const std::filesystem::path archive = output.path() / "content.apak";
    std::string error;
    REQUIRE(core::write_archive_from_directory(packed.path(), archive, error));

    core::vfs files;
    files.mount(std::make_unique<core::archive_mount>(archive));
    files.mount_directory(base.path());
    files.mount_directory(overlay.path());
    CHECK(files.list_directory("objects") == std::vector<std::string>{"a.json", "b.json", "d.json", "e.json"});
    CHECK(files.list_directory("objects/deeper") == std::vector<std::string>{"c.json", "f.json"});
    CHECK(files.list_directory(base.path() / "objects") == std::vector<std::string>{"a.json", "b.json"});
    CHECK(files.list_directory("nowhere").empty());

    // The overlay's copy goes first, then the base's shows through; an archive's entry cannot be deleted.
    CHECK(files.remove_file("objects/b.json", &error));
    CHECK_FALSE(std::filesystem::exists(overlay.path() / "objects/b.json"));
    CHECK(files.exists("objects/b.json"));
    CHECK(files.remove_file("objects/b.json", &error));
    CHECK_FALSE(files.exists("objects/b.json"));
    CHECK_FALSE(files.remove_file("objects/b.json", &error));
    CHECK_FALSE(files.remove_file("objects/e.json", &error));
    CHECK(files.exists("objects/e.json"));
}

TEST_CASE("vfs: an archive read through bytes in memory lists and reads what the file mount reads")
{
    const tests::temporary_directory source;
    source.write_file("textures/wood.txt", "grain");
    source.write_file("scenes/main.scene.json", "{\"nodes\": []}");
    source.write_file("empty.txt", "");
    const tests::temporary_directory output;
    const std::filesystem::path archive = output.path() / "content.apak";
    std::string error;
    REQUIRE(core::write_archive_from_directory(source.path(), archive, error));
    std::vector<std::byte> whole;
    REQUIRE(core::os::read_file(archive, whole));

    const core::archive_mount from_file{archive};
    const core::archive_mount from_memory{std::make_shared<core::memory_byte_source>(whole, "fetched.apak")};
    REQUIRE(from_file.valid());
    REQUIRE(from_memory.valid());
    CHECK(from_memory.archive().empty());
    CHECK(from_memory.describe().find("fetched.apak") != std::string::npos);
    REQUIRE(from_memory.entries().size() == from_file.entries().size());
    for (const auto& [path, entry] : from_file.entries())
    {
        INFO(path);
        std::vector<std::byte> expected;
        std::vector<std::byte> actual;
        REQUIRE(from_file.read(path, expected, error));
        REQUIRE(from_memory.read(path, actual, error));
        CHECK(actual == expected);
        CHECK(from_memory.file_size(path) == entry.size);
        if (entry.size >= 3)
        {
            REQUIRE(from_file.read_range(path, 1, 2, expected, error));
            REQUIRE(from_memory.read_range(path, 1, 2, actual, error));
            CHECK(actual == expected);
        }
    }
    std::vector<std::string> listed;
    from_memory.list("textures", listed);
    CHECK(listed == std::vector<std::string>{"wood.txt"});
    std::vector<std::byte> bytes;
    CHECK_FALSE(from_memory.read_range("textures/wood.txt", 3, 4, bytes, error));
    CHECK_FALSE(from_memory.read("textures/stone.txt", bytes, error));
    // Bytes in memory have no modification time.
    CHECK_FALSE(from_memory.last_write_time("textures/wood.txt").has_value());

    core::vfs files;
    files.mount(std::make_shared<core::archive_mount>(std::make_shared<core::memory_byte_source>(whole)));
    CHECK(files.read_file("scenes/main.scene.json", bytes));
    CHECK(text_of(bytes) == "{\"nodes\": []}");
}

TEST_CASE("vfs: bytes in memory that are not a whole archive mount as empty")
{
    const tests::scoped_log_level quiet{core::logging::verbosity::fatal};
    const tests::temporary_directory output;
    const std::filesystem::path archive = output.path() / "content.apak";
    {
        core::archive_writer writer;
        std::string error;
        REQUIRE(writer.open(archive, error));
        REQUIRE(writer.add("file.txt", "0123456789", 10, error));
        REQUIRE(writer.finish(error));
    }
    std::vector<std::byte> whole;
    REQUIRE(core::os::read_file(archive, whole));

    std::vector<std::byte> cut = whole;
    cut.resize(cut.size() - 4);
    const core::archive_mount truncated{std::make_shared<core::memory_byte_source>(cut)};
    CHECK_FALSE(truncated.valid());
    CHECK_FALSE(truncated.exists("file.txt"));

    std::vector<std::byte> corrupt = whole;
    corrupt[0] = std::byte{'X'};
    CHECK_FALSE(core::archive_mount{std::make_shared<core::memory_byte_source>(corrupt)}.valid());
    CHECK_FALSE(core::archive_mount{std::make_shared<core::memory_byte_source>(std::vector<std::byte>{})}.valid());
}

TEST_CASE("vfs: a byte source reads a range whole or fails, naming itself")
{
    const core::memory_byte_source memory{{std::byte{1}, std::byte{2}, std::byte{3}}, "three bytes"};
    CHECK(memory.size() == 3);
    std::vector<std::byte> out{std::byte{9}};
    std::string error;
    CHECK(memory.read(1, 2, out, error));
    CHECK(out == std::vector<std::byte>{std::byte{2}, std::byte{3}});
    CHECK(memory.read(3, 0, out, error));
    CHECK(out.empty());
    CHECK_FALSE(memory.read(2, 2, out, error));
    CHECK(out.empty());
    CHECK(error.find("three bytes") != std::string::npos);

    const tests::temporary_directory directory;
    const core::file_byte_source file{directory.write_file("data.bin", "abcdef")};
    CHECK(file.size() == 6);
    CHECK(file.read(2, 3, out, error));
    CHECK(text_of(out) == "cde");
    CHECK(file.last_write_time().has_value());
    const core::file_byte_source missing{directory.path() / "missing.bin"};
    CHECK_FALSE(missing.size().has_value());
    CHECK_FALSE(missing.read(0, 1, out, error));
}
