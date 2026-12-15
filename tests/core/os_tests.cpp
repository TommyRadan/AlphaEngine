// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <string>
#include <vector>

#include <core/os/directory_watcher.hpp>
#include <core/os/os.hpp>
#include <core/vfs/vfs.hpp>
#include <tests/support/test_support.hpp>

// Each name below is written as UTF-8 text, and every path is built from it with core::os::utf8_path, the way the
// engine builds one from what the OS or a file hands it.

namespace
{
    constexpr const char* k_directory_name = "mapa ž 模型";
    constexpr const char* k_file_name = "datoteka ž 模型.txt";
} // namespace

TEST_CASE("os: a non-ASCII path converts to UTF-8 text and back, with native or generic separators")
{
    const std::filesystem::path path = core::os::utf8_path(k_directory_name) / core::os::utf8_path(k_file_name);
    CHECK(core::os::utf8_path(core::os::path_to_utf8(path)) == path);
    CHECK(core::os::generic_path_to_utf8(path) == std::string{k_directory_name} + "/" + k_file_name);
}

TEST_CASE("os: open_file writes and reads a file by a non-ASCII path")
{
    tests::temporary_directory directory;
    const std::filesystem::path path = directory.path() / core::os::utf8_path(k_file_name);

    std::FILE* file = core::os::open_file(path, "wb");
    REQUIRE(file != nullptr);
    CHECK(std::fputs("line\n", file) >= 0);
    CHECK(std::fclose(file) == 0);
    CHECK(tests::read_file(path) == "line\n");

    CHECK(core::os::open_file(directory.path() / "missing" / "file.txt", "r") == nullptr);
}

TEST_CASE("os: replace_file swaps a file's bytes in one step and leaves no temporary file")
{
    tests::temporary_directory directory;
    const std::filesystem::path file = directory.write_file("settings.json", "old");
    const std::string text = "new and longer";
    REQUIRE(core::os::replace_file(file, text.data(), text.size()));
    CHECK(tests::read_file(file) == text);
    // No temporary file is left beside it.
    const auto files_in = [&directory]
    {
        std::vector<std::string> names;
        for (const auto& entry : std::filesystem::directory_iterator{directory.path()})
        {
            names.push_back(entry.path().filename().string());
        }
        std::sort(names.begin(), names.end());
        return names;
    };
    CHECK(files_in() == std::vector<std::string>{"settings.json"});

    // A target it cannot replace (a directory in the way) keeps what was there, and no temporary file.
    std::filesystem::create_directories(directory.path() / "taken" / "inside");
    std::string error;
    CHECK_FALSE(core::os::replace_file(directory.path() / "taken", text.data(), text.size(), &error));
    CHECK_FALSE(error.empty());
    CHECK(std::filesystem::is_directory(directory.path() / "taken" / "inside"));
    CHECK(files_in() == std::vector<std::string>{"settings.json", "taken"});
}

TEST_CASE("os: the directory watcher reports a non-ASCII file by a path that names it")
{
    tests::temporary_directory directory;
    core::os::directory_watcher watcher{directory.path()};
    CHECK(watcher.poll().empty());

    const std::filesystem::path written =
        directory.write_file(std::string{k_directory_name} + "/" + k_file_name, "text");
    const std::vector<core::os::file_change> changes = watcher.poll();
    REQUIRE(changes.size() == 1);
    CHECK(changes.front().change == core::os::file_change::kind::added);
    CHECK(changes.front().path.filename() == written.filename());
    CHECK(core::os::file_exists(changes.front().path));
}

TEST_CASE("vfs: a non-ASCII native path keeps its UTF-8 name in its canonical key")
{
    tests::temporary_directory directory;
    const std::filesystem::path written = directory.write_file(k_file_name, "text");
    const std::string key = core::default_vfs().canonical_key(written);
    CHECK(key.ends_with(core::os::fold_path_case(k_file_name)));
}
