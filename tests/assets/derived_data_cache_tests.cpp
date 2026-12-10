// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <chrono>
#include <cstddef>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include <assets/derived_data_cache.hpp>
#include <core/log.hpp>
#include <tests/support/test_support.hpp>

namespace
{
    std::vector<std::byte> bytes_of(const std::string& text)
    {
        std::vector<std::byte> out(text.size());
        for (std::size_t i = 0; i < text.size(); ++i)
        {
            out[i] = static_cast<std::byte>(text[i]);
        }
        return out;
    }

    // A key over @p source's file and @p settings, as a processor at @p version would make it.
    std::string key_of(const std::filesystem::path& source, const std::string& settings, std::uint32_t version = 1)
    {
        assets::derived_data_key key{"texture", version};
        key.add("settings", settings);
        key.add_file("source", source);
        return key.finish();
    }
} // namespace

TEST_CASE("derived data cache: a hit returns what was put, and a change to any input misses")
{
    tests::temporary_directory directory;
    const std::filesystem::path source = directory.write_file("source.png", "pixels");
    const std::filesystem::path other = directory.write_file("other.png", "pixels");
    assets::derived_data_cache cache{directory.path() / "local"};

    const std::string key = key_of(source, R"({"mipmaps":true})");
    CHECK(key.size() == 64);
    CHECK_FALSE(cache.get(key).has_value());
    REQUIRE(cache.put(key, bytes_of("cooked")));
    CHECK(cache.get(key) == bytes_of("cooked"));
    CHECK(cache.hits() == 1);
    CHECK(cache.misses() == 1);

    // The same content under another file name keys the same; any other input does not.
    CHECK(key_of(other, R"({"mipmaps":true})") == key);
    CHECK(key_of(source, R"({"mipmaps":false})") != key);
    CHECK(key_of(source, R"({"mipmaps":true})", 2) != key);
    directory.write_file("source.png", "pixels!");
    CHECK(key_of(source, R"({"mipmaps":true})") != key);
    CHECK(key_of(directory.path() / "missing.png", R"({"mipmaps":true})") != key);

    // Labels and lengths are keyed: moving bytes from one input to the next changes the key.
    assets::derived_data_key split_a{"model", 1};
    split_a.add("a", "xy");
    split_a.add("b", "z");
    assets::derived_data_key split_b{"model", 1};
    split_b.add("a", "x");
    split_b.add("b", "yz");
    CHECK(split_a.finish() != split_b.finish());

    // A key that is not one a key builder makes names no file.
    CHECK_FALSE(cache.put("../escape", bytes_of("x")));
    CHECK_FALSE(cache.get("../escape").has_value());
}

TEST_CASE("derived data cache: a shared store answers a local miss and fills the local store")
{
    tests::temporary_directory directory;
    const std::filesystem::path shared = directory.path() / "shared";
    const std::string key = key_of(directory.write_file("a.png", "a"), "{}");
    {
        assets::derived_data_cache writer{directory.path() / "first", shared};
        REQUIRE(writer.put(key, bytes_of("made once")));
    }
    assets::derived_data_cache reader{directory.path() / "second", shared};
    CHECK(reader.get(key) == bytes_of("made once"));
    CHECK(reader.shared_hits() == 1);
    // Now held locally: the shared store is not needed for it.
    std::filesystem::remove_all(shared);
    CHECK(reader.get(key) == bytes_of("made once"));
    CHECK(reader.shared_hits() == 1);
    CHECK(reader.hits() == 2);
}

TEST_CASE("derived data cache: an entry that is not whole is a miss and is removed")
{
    tests::temporary_directory directory;
    const std::string key = key_of(directory.write_file("a.png", "a"), "{}");
    assets::derived_data_cache cache{directory.path() / "local"};
    REQUIRE(cache.put(key, bytes_of("payload")));
    const std::filesystem::path entry = directory.path() / "local" / key.substr(0, 2) / key;
    REQUIRE(std::filesystem::exists(entry));
    std::filesystem::resize_file(entry, std::filesystem::file_size(entry) - 1);
    const tests::scoped_log_level quiet{core::logging::verbosity::error};
    CHECK_FALSE(cache.get(key).has_value());
    CHECK_FALSE(std::filesystem::exists(entry));
}

TEST_CASE("derived data cache: trimming keeps the local store under its limit, dropping what was used longest ago")
{
    tests::temporary_directory directory;
    const std::vector<std::byte> kilobyte(1024, std::byte{7});
    assets::derived_data_cache cache{directory.path() / "local", {}, 4 * 1024};
    std::vector<std::string> keys;
    for (int i = 0; i < 8; ++i)
    {
        keys.push_back(key_of(directory.write_file("f" + std::to_string(i), std::to_string(i)), "{}"));
        REQUIRE(cache.put(keys.back(), kilobyte));
        // Each entry written at a time of its own, oldest first.
        const std::filesystem::path entry = directory.path() / "local" / keys.back().substr(0, 2) / keys.back();
        std::filesystem::last_write_time(
            entry, std::filesystem::file_time_type::clock::now() - std::chrono::hours{24} + std::chrono::minutes{i});
    }
    // A hit is a use: the first entry is now the most recent.
    REQUIRE(cache.get(keys.front()).has_value());

    const assets::derived_data_trim trimmed = cache.trim();
    CHECK(trimmed.kept_bytes <= 4 * 1024);
    CHECK(cache.local_size() == trimmed.kept_bytes);
    CHECK(trimmed.removed > 0);
    CHECK(cache.get(keys.front()).has_value());
    CHECK_FALSE(cache.get(keys[1]).has_value());
    CHECK(cache.get(keys.back()).has_value());
    // Within its limit, a trim removes nothing.
    CHECK(cache.trim().removed == 0);
}
