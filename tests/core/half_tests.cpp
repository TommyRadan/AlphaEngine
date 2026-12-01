// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <bit>
#include <cmath>
#include <cstdint>
#include <limits>

#include <core/math/half.hpp>

using core::math::float_to_half;
using core::math::half_to_float;

TEST_CASE("half: exactly representable values convert to their binary16 patterns")
{
    CHECK(float_to_half(0.0f) == 0x0000);
    CHECK(float_to_half(-0.0f) == 0x8000);
    CHECK(float_to_half(1.0f) == 0x3C00);
    CHECK(float_to_half(-2.0f) == 0xC000);
    CHECK(float_to_half(0.5f) == 0x3800);
    CHECK(float_to_half(0.333251953125f) == 0x3555);
    CHECK(float_to_half(65504.0f) == 0x7BFF);
    CHECK(float_to_half(std::ldexp(1.0f, -14)) == 0x0400);
    CHECK(float_to_half(std::ldexp(1.0f, -24)) == 0x0001);
    CHECK(float_to_half(std::ldexp(1023.0f, -24)) == 0x03FF);
}

TEST_CASE("half: every finite half round-trips through float")
{
    for (uint32_t bits = 0; bits <= 0xFFFFu; ++bits)
    {
        const auto half = static_cast<uint16_t>(bits);
        if ((half & 0x7C00u) == 0x7C00u)
        {
            continue;
        }
        REQUIRE(float_to_half(half_to_float(half)) == half);
    }
}

TEST_CASE("half: values between two halves round to nearest, ties to even")
{
    // Halves around 1 are 2^-10 apart.
    const float step = std::ldexp(1.0f, -10);
    CHECK(float_to_half(1.0f + step * 0.25f) == 0x3C00);
    CHECK(float_to_half(1.0f + step * 0.75f) == 0x3C01);
    CHECK(float_to_half(1.0f + step * 0.5f) == 0x3C00);
    CHECK(float_to_half(1.0f + step * 1.5f) == 0x3C02);
    // The rounding carry moves into the next exponent.
    CHECK(float_to_half(std::nextafter(2.0f, 0.0f)) == 0x4000);
    // Subnormals round the same way, in units of 2^-24.
    const float unit = std::ldexp(1.0f, -24);
    CHECK(float_to_half(unit * 0.5f) == 0x0000);
    CHECK(float_to_half(unit * 0.75f) == 0x0001);
    CHECK(float_to_half(unit * 1.5f) == 0x0002);
    CHECK(float_to_half(unit * 2.5f) == 0x0002);
    CHECK(float_to_half(-unit * 0.25f) == 0x8000);
}

TEST_CASE("half: magnitudes past the largest half become infinity, and infinity and NaN carry over")
{
    CHECK(float_to_half(65519.0f) == 0x7BFF);
    CHECK(float_to_half(65520.0f) == 0x7C00);
    CHECK(float_to_half(1.0e6f) == 0x7C00);
    CHECK(float_to_half(-1.0e6f) == 0xFC00);
    CHECK(float_to_half(std::numeric_limits<float>::max()) == 0x7C00);
    CHECK(float_to_half(std::numeric_limits<float>::infinity()) == 0x7C00);
    CHECK(float_to_half(-std::numeric_limits<float>::infinity()) == 0xFC00);

    const uint16_t nan = float_to_half(std::numeric_limits<float>::quiet_NaN());
    CHECK((nan & 0x7C00u) == 0x7C00u);
    CHECK((nan & 0x03FFu) != 0u);
    // A signalling NaN whose payload sits only in the dropped low bits
    // still converts to a NaN, not to infinity.
    const uint16_t low_payload = float_to_half(std::bit_cast<float>(0x7F800001u));
    CHECK((low_payload & 0x7C00u) == 0x7C00u);
    CHECK((low_payload & 0x03FFu) != 0u);

    CHECK(std::isinf(half_to_float(0x7C00)));
    CHECK(std::isnan(half_to_float(0x7E00)));
}

TEST_CASE("half: a float's raw bits are not its half pattern")
{
    // A float32 copied byte for byte into a 16-bit float texture reads as
    // two halves: the low one is mantissa bits and can be infinity or NaN.
    const float value = std::bit_cast<float>(0x3F2A7C00u);
    const auto low_half = static_cast<uint16_t>(std::bit_cast<uint32_t>(value) & 0xFFFFu);
    CHECK(std::isinf(half_to_float(low_half)));
    CHECK(std::isfinite(half_to_float(float_to_half(value))));
    CHECK(half_to_float(float_to_half(value)) == doctest::Approx(value).epsilon(1.0e-3));
}
