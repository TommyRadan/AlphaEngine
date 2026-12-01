// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include <core/os/os.hpp>
#include <core/vfs/archive.hpp>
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
