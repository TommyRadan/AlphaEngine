// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cstddef>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include <assets/derived_data_cache.hpp>
#include <runtime/shader_binary_cache.hpp>
#include <tests/support/test_support.hpp>

TEST_CASE("shader binary cache: a binary one machine compiled serves another through the shared layer")
{
    const tests::temporary_directory shared;
    const tests::temporary_directory first_local;
    const tests::temporary_directory second_local;
    assets::derived_data_cache first_cache{first_local.path(), shared.path()};
    assets::derived_data_cache second_cache{second_local.path(), shared.path()};
    runtime::shader_binary_cache first{first_cache};
    runtime::shader_binary_cache second{second_cache};

    const std::string key(64, 'a');
    const std::vector<std::byte> binary{std::byte{1}, std::byte{2}, std::byte{3}, std::byte{4}};
    CHECK_FALSE(second.get(key).has_value());
    first.put(key, binary);

    // The first machine has it in its local store.
    const std::optional<runtime::shader_binary_cache::found> own = first.get(key);
    REQUIRE(own.has_value());
    CHECK(own->bytes == binary);
    CHECK_FALSE(own->shared);

    // The second takes it from the shared layer once, then from its own local store.
    const std::optional<runtime::shader_binary_cache::found> fetched = second.get(key);
    REQUIRE(fetched.has_value());
    CHECK(fetched->bytes == binary);
    CHECK(fetched->shared);
    const std::optional<runtime::shader_binary_cache::found> again = second.get(key);
    REQUIRE(again.has_value());
    CHECK_FALSE(again->shared);
}

TEST_CASE("shader binary cache: a binary the seed holds is taken once and kept in the local store")
{
    const tests::temporary_directory seed;
    const tests::temporary_directory local;
    const std::string key(64, 'b');
    const std::vector<std::byte> binary{std::byte{5}, std::byte{6}, std::byte{7}, std::byte{8}};
    {
        assets::derived_data_cache shipped{seed.path()};
        REQUIRE(shipped.put(key, binary));
    }

    assets::derived_data_cache cache{local.path()};
    runtime::shader_binary_cache store{cache, seed.path()};
    CHECK_FALSE(store.get(std::string(64, 'c')).has_value());
    const std::optional<runtime::shader_binary_cache::found> seeded = store.get(key);
    REQUIRE(seeded.has_value());
    CHECK(seeded->bytes == binary);
    CHECK_FALSE(seeded->shared);
    CHECK(store.seeded() == 1);

    // The local store holds it now, so a store without the seed serves it too.
    runtime::shader_binary_cache unseeded{cache};
    const std::optional<runtime::shader_binary_cache::found> kept = unseeded.get(key);
    REQUIRE(kept.has_value());
    CHECK(kept->bytes == binary);
    CHECK(store.get(key).has_value());
    CHECK(store.seeded() == 1);
}

TEST_CASE("shader binary cache: the engine's shipped cache is the directory beside its built-in content")
{
    const tests::temporary_directory bin;
    const std::filesystem::path content = bin.path() / "engine_content";
    std::filesystem::create_directories(content);
    CHECK(runtime::find_engine_shader_cache(content).empty());
    CHECK(runtime::find_engine_shader_cache({}).empty());

    const std::filesystem::path shipped = bin.path() / std::string{runtime::engine_shader_cache_directory};
    std::filesystem::create_directories(shipped);
    CHECK(runtime::find_engine_shader_cache(content) == shipped);
    CHECK(runtime::find_engine_shader_cache(content / "") == shipped);
}
