// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cstddef>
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
