// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <span>
#include <vector>

#include <assets/image.hpp>
#include <assets/virtual_texture.hpp>

namespace
{
    // An image whose texel at (x, y) holds x in R and y in G, so a page's
    // texels say where in the level they came from.
    assets::image coordinates(std::uint32_t width, std::uint32_t height)
    {
        auto texels = std::make_unique<assets::color[]>(static_cast<std::size_t>(width) * height);
        for (std::uint32_t y = 0; y < height; ++y)
        {
            for (std::uint32_t x = 0; x < width; ++x)
            {
                texels[static_cast<std::size_t>(y) * width + x] =
                    assets::color{static_cast<std::uint8_t>(x), static_cast<std::uint8_t>(y), 7, 255};
            }
        }
        return assets::image{width, height, texels.release()};
    }

    assets::color texel_of(std::span<const std::byte> page, std::uint32_t stride, std::uint32_t x, std::uint32_t y)
    {
        assets::color texel{};
        std::memcpy(&texel, page.data() + (static_cast<std::size_t>(y) * stride + x) * 4, 4);
        return texel;
    }
} // namespace

TEST_CASE("virtual texture: the layout covers the image with as few levels as reach one page")
{
    const auto layout = assets::plan_virtual_texture(100, 40, 16, 2, assets::color_space::srgb);
    REQUIRE(layout.has_value());
    // 100 texels need 7 pages of 16, so 8 across: levels of 8, 4, 2 and 1 pages.
    CHECK(layout->level_count == 4);
    CHECK(layout->virtual_size() == 128);
    CHECK(layout->pages_across(0) == 8);
    CHECK(layout->pages_across(3) == 1);
    CHECK(layout->pages_across(4) == 0);
    CHECK(layout->page_stride() == 20);
    CHECK(layout->page_count() == 64 + 16 + 4 + 1);
    CHECK(layout->uv_scale_u() == doctest::Approx(100.0 / 128.0));
    CHECK(layout->uv_scale_v() == doctest::Approx(40.0 / 128.0));
    CHECK(layout->page_index({1, 0, 0}) == 64);
    CHECK(layout->page_index({1, 3, 2}) == 64 + 2 * 4 + 3);
    CHECK(layout->page_offset({0, 0, 0}) == assets::virtual_texture_header_size);
    CHECK(layout->file_size() == assets::virtual_texture_header_size + 85 * 20 * 20 * 4);

    CHECK_FALSE(assets::plan_virtual_texture(0, 4, 16, 2, assets::color_space::srgb).has_value());
    CHECK_FALSE(assets::plan_virtual_texture(4, 4, 0, 0, assets::color_space::srgb).has_value());
    CHECK_FALSE(assets::plan_virtual_texture(1u << 20, 4, 16, 2, assets::color_space::srgb).has_value());
    // A small image is one page, one level.
    CHECK(assets::plan_virtual_texture(10, 10, 16, 2, assets::color_space::srgb)->level_count == 1);
}

TEST_CASE("virtual texture: the header reads back as the layout it was written from")
{
    const auto layout = assets::plan_virtual_texture(300, 200, 64, 4, assets::color_space::linear);
    REQUIRE(layout.has_value());
    const std::vector<std::byte> header = assets::encode_virtual_texture_header(*layout);
    REQUIRE(header.size() == assets::virtual_texture_header_size);
    const auto read = assets::read_virtual_texture_layout(header.data(), header.size());
    REQUIRE(read.has_value());
    CHECK(read->width == 300);
    CHECK(read->height == 200);
    CHECK(read->page_size == 64);
    CHECK(read->border == 4);
    CHECK(read->level_count == layout->level_count);
    CHECK(read->space == assets::color_space::linear);

    CHECK_FALSE(assets::read_virtual_texture_layout(header.data(), header.size() - 1).has_value());
    std::vector<std::byte> broken = header;
    broken[0] = std::byte{'X'};
    CHECK_FALSE(assets::read_virtual_texture_layout(broken.data(), broken.size()).has_value());
    broken = header;
    broken[24] = std::byte{9};
    CHECK_FALSE(assets::read_virtual_texture_layout(broken.data(), broken.size()).has_value());
}

TEST_CASE("virtual texture: a page holds its square of the level and a border from its neighbours")
{
    // 40x24 texels in pages of 8 with a border of 2: an extent of 64.
    const assets::image source = coordinates(40, 24);
    const std::vector<std::byte> file = assets::encode_virtual_texture(source, assets::color_space::srgb, 8, 2);
    const auto layout = assets::read_virtual_texture_layout(file.data(), file.size());
    REQUIRE(layout.has_value());
    REQUIRE(layout->level_count == 4);
    REQUIRE(file.size() == layout->file_size());

    const std::uint32_t stride = layout->page_stride();
    const auto page_bytes = [&](assets::virtual_page page)
    { return std::span<const std::byte>{file}.subspan(layout->page_offset(page), layout->page_bytes()); };

    // Page (1, 1) of level 0 starts at texel (8, 8); its border reaches back to (6, 6).
    const auto inner = page_bytes({0, 1, 1});
    CHECK(texel_of(inner, stride, 0, 0).r == 6);
    CHECK(texel_of(inner, stride, 0, 0).g == 6);
    CHECK(texel_of(inner, stride, 2, 2).r == 8);
    CHECK(texel_of(inner, stride, 11, 11).r == 17);
    CHECK(texel_of(inner, stride, 11, 11).g == 17);

    // The first page's border clamps at the extent's edge.
    const auto corner = page_bytes({0, 0, 0});
    CHECK(texel_of(corner, stride, 0, 0).r == 0);
    CHECK(texel_of(corner, stride, 1, 3).r == 0);
    CHECK(texel_of(corner, stride, 1, 3).g == 1);

    // Past the image the last column repeats out to the extent.
    const auto beyond = page_bytes({0, 6, 0});
    CHECK(texel_of(beyond, stride, 2, 2).r == 39);
    CHECK(texel_of(beyond, stride, 2, 2).g == 0);

    // A coarser level averages the level above it: level 1 texel (0, 0)
    // covers (0..1, 0..1), whose R averages to 0.5, rounded to 1.
    const auto coarse = page_bytes({1, 0, 0});
    CHECK(texel_of(coarse, stride, 2, 2).r == 1);
    CHECK(texel_of(coarse, stride, 3, 2).r == 3);
    CHECK(texel_of(coarse, stride, 2, 2).b == 7);
}

TEST_CASE("virtual texture: a page is extracted only into room for it")
{
    const auto layout = assets::plan_virtual_texture(16, 16, 8, 1, assets::color_space::srgb);
    REQUIRE(layout.has_value());
    const std::vector<assets::image> levels = assets::virtual_texture_levels(coordinates(16, 16), *layout);
    REQUIRE(levels.size() == 2);
    CHECK(levels[1].get_width() == 8);
    std::vector<std::byte> page(layout->page_bytes() - 1);
    CHECK_FALSE(assets::extract_virtual_page(levels[0], *layout, {0, 0, 0}, page));
    page.resize(layout->page_bytes());
    CHECK(assets::extract_virtual_page(levels[0], *layout, {0, 1, 1}, page));
    CHECK_FALSE(assets::extract_virtual_page(levels[0], *layout, {0, 2, 0}, page));
    CHECK_FALSE(assets::extract_virtual_page(levels[1], *layout, {2, 0, 0}, page));
}

TEST_CASE("virtual texture: a page's parent covers it one level coarser")
{
    CHECK(assets::parent_page({0, 5, 2}) == assets::virtual_page{1, 2, 1});
    CHECK(assets::parent_page({2, 1, 0}) == assets::virtual_page{3, 0, 0});
}
