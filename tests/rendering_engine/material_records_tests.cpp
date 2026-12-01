// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <array>
#include <cstddef>
#include <cstdint>

#include <rendering_engine/materials/material_records.hpp>

namespace
{
    using rendering_engine::material_records;

    std::array<std::byte, 16> filled(uint8_t value)
    {
        std::array<std::byte, 16> bytes{};
        bytes.fill(std::byte{value});
        return bytes;
    }
} // namespace

TEST_CASE("material records: slots go out lowest first and the table grows to hold them")
{
    material_records records{32};
    CHECK(records.allocate() == 0);
    CHECK(records.allocate() == 1);
    CHECK(records.allocate() == 2);
    CHECK(records.slot_count() == 3);
    CHECK(records.live() == 3);
    CHECK(records.bytes().size() == 3 * 32);
}

TEST_CASE("material records: a released slot is reused, the lowest first, with its record zeroed")
{
    material_records records{16};
    for (int i = 0; i < 4; ++i)
    {
        records.allocate();
    }
    CHECK(records.write(1, filled(7)));
    records.release(3);
    records.release(1);
    CHECK(records.live() == 2);
    CHECK(records.allocate() == 1);
    for (std::byte b : records.record(1))
    {
        CHECK(b == std::byte{0});
    }
    CHECK(records.allocate() == 3);
    CHECK(records.allocate() == 4);
    CHECK(records.slot_count() == 5);
}

TEST_CASE("material records: releasing a slot that is not allocated changes nothing")
{
    material_records records{16};
    records.allocate();
    records.release(5);
    records.release(0);
    records.release(0);
    CHECK(records.live() == 0);
    CHECK(records.allocate() == 0);
    CHECK(records.allocate() == 1);
}

TEST_CASE("material records: a write reports whether the record changed and zeroes what it does not cover")
{
    material_records records{32};
    const uint32_t a = records.allocate();
    const uint32_t b = records.allocate();

    CHECK(records.write(b, filled(9)));
    CHECK_FALSE(records.write(b, filled(9)));

    const std::array<std::byte, 32> whole = []
    {
        std::array<std::byte, 32> bytes{};
        bytes.fill(std::byte{3});
        return bytes;
    }();
    CHECK(records.write(a, whole));
    // A shorter write over a longer record clears the tail, which is a change.
    CHECK(records.write(a, filled(3)));
    const auto record = records.record(a);
    CHECK(record[15] == std::byte{3});
    CHECK(record[16] == std::byte{0});
    CHECK(record[31] == std::byte{0});

    // Records sit at their slot's offset and do not touch each other.
    CHECK(records.record(b)[0] == std::byte{9});
    CHECK(records.bytes()[32] == std::byte{9});
}
