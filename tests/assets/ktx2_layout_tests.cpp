// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

#include <assets/color.hpp>
#include <assets/image.hpp>
#include <assets/ktx2_layout.hpp>
#include <assets/ktx2_writer.hpp>

TEST_CASE("ktx2 layout: a cooked texture's levels lie smallest first, back to back, and it can stream")
{
    const assets::image base{64, 32, assets::color{10, 20, 30, 255}};
    const std::vector<std::byte> file = assets::encode_ktx2_rgba8(base, assets::color_space::srgb, true);
    REQUIRE(assets::ktx2_level_count(file.data(), file.size()) == 7);

    const std::optional<assets::ktx2_layout> layout = assets::read_ktx2_layout(file.data(), file.size());
    REQUIRE(layout.has_value());
    CHECK(layout->width == 64);
    CHECK(layout->height == 32);
    CHECK(layout->plain_2d);
    CHECK(layout->supercompression == 0);
    REQUIRE(layout->levels.size() == 7);
    for (std::uint32_t level = 0; level < 7; ++level)
    {
        CHECK(layout->levels[level].length == assets::rgba8_level_bytes(64, 32, level));
        CHECK(layout->levels[level].offset + layout->levels[level].length <= file.size());
    }
    CHECK(layout->levels[6].offset < layout->levels[0].offset);
    CHECK(assets::ktx2_streamable(*layout));

    // The header and index alone are enough.
    CHECK(assets::read_ktx2_layout(file.data(), assets::ktx2_index_size(7)).has_value());
    CHECK_FALSE(assets::read_ktx2_layout(file.data(), assets::ktx2_index_size(7) - 1).has_value());
}

TEST_CASE("ktx2 layout: a single level, or bytes that are not KTX2, do not stream")
{
    const assets::image base{16, 16, assets::color{1, 2, 3, 4}};
    const std::vector<std::byte> single = assets::encode_ktx2_rgba8(base, assets::color_space::linear, false);
    const std::optional<assets::ktx2_layout> layout = assets::read_ktx2_layout(single.data(), single.size());
    REQUIRE(layout.has_value());
    CHECK(layout->levels.size() == 1);
    CHECK_FALSE(assets::ktx2_streamable(*layout));

    std::vector<std::byte> garbage(256, std::byte{0x42});
    CHECK_FALSE(assets::ktx2_level_count(garbage.data(), garbage.size()).has_value());
    CHECK_FALSE(assets::read_ktx2_layout(garbage.data(), garbage.size()).has_value());

    const std::vector<std::byte> chain = assets::encode_ktx2_rgba8(base, assets::color_space::srgb, true);
    assets::ktx2_layout compressed = *assets::read_ktx2_layout(chain.data(), chain.size());
    CHECK(assets::ktx2_streamable(compressed));
    compressed.supercompression = 2;
    CHECK_FALSE(assets::ktx2_streamable(compressed));
}

TEST_CASE("ktx2 layout: the bytes of an RGBA8 level halve each side down to one texel")
{
    CHECK(assets::rgba8_level_bytes(1024, 512, 0) == 1024u * 512u * 4u);
    CHECK(assets::rgba8_level_bytes(1024, 512, 1) == 512u * 256u * 4u);
    CHECK(assets::rgba8_level_bytes(1024, 512, 10) == 4u);
    CHECK(assets::rgba8_level_bytes(1024, 512, 12) == 4u);
}
