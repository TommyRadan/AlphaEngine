// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <optional>
#include <string>
#include <unordered_set>

#include <core/guid.hpp>

TEST_CASE("guid: a default guid is nil, a generated one is not and they differ")
{
    CHECK(core::guid{}.is_nil());
    std::unordered_set<core::guid> seen;
    for (int i = 0; i < 1000; ++i)
    {
        const core::guid id = core::guid::generate();
        CHECK_FALSE(id.is_nil());
        CHECK(seen.insert(id).second);
    }
}

TEST_CASE("guid: the text form is 32 lowercase hex digits that parse back to the same guid")
{
    const core::guid id{0x0123456789abcdefULL, 0xfedcba9876543210ULL};
    CHECK(id.to_string() == "0123456789abcdeffedcba9876543210");
    CHECK(core::guid::parse(id.to_string()) == id);
    CHECK(core::guid::parse("0123456789ABCDEFFEDCBA9876543210") == id);
    CHECK(core::guid{}.to_string() == std::string(32, '0'));

    const core::guid random = core::guid::generate();
    CHECK(core::guid::parse(random.to_string()) == random);
}

TEST_CASE("guid: text that is not 32 hex digits does not parse")
{
    CHECK_FALSE(core::guid::parse("").has_value());
    CHECK_FALSE(core::guid::parse("0123456789abcdef").has_value());
    CHECK_FALSE(core::guid::parse("0123456789abcdeffedcba98765432100").has_value());
    CHECK_FALSE(core::guid::parse("0123456789abcdeffedcba987654321g").has_value());
    CHECK_FALSE(core::guid::parse("01234567-89ab-cdef-fedc-ba9876543210").has_value());
}

TEST_CASE("guid: guids order and compare by value")
{
    const core::guid a{1, 2};
    const core::guid b{1, 3};
    const core::guid c{2, 0};
    CHECK(a < b);
    CHECK(b < c);
    CHECK(a == core::guid{1, 2});
    CHECK(a != b);
}
