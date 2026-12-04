// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <string>
#include <typeindex>

#include <core/type_key.hpp>
#include <tests/support/test_support.hpp>

namespace
{
    // Shares its name with a type of support/type_key_probe.cpp.
    struct probe
    {
    };
} // namespace

TEST_CASE("type key: a type's key is the same wherever it is taken, and differs from another type's")
{
    CHECK(core::type_key_of<std::string>() == core::type_key_of(std::type_index{typeid(std::string)}));
    CHECK(core::type_key_of<std::string>() != core::type_key_of<int>());
    CHECK(core::type_key_of<probe>() == core::type_key_of<probe>());
}

TEST_CASE("type key: two translation units' types of one name in anonymous namespaces have different keys")
{
    CHECK(core::type_key_of<probe>() != tests::other_probe_type_key());
}
