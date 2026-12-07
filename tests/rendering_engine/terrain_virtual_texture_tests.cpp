// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <optional>
#include <vector>

#include <assets/color.hpp>
#include <assets/image.hpp>
#include <assets/virtual_texture.hpp>
#include <core/math/vec4.hpp>
#include <rendering_engine/terrain/terrain_virtual_texture.hpp>

namespace
{
    using layer_images = std::array<assets::image, rendering_engine::terrain_layer_count>;
    using layer_colors = std::array<core::math::vec4, rendering_engine::terrain_layer_count>;

    const layer_colors white{core::math::vec4{1.0f, 1.0f, 1.0f, 1.0f},
                             core::math::vec4{1.0f, 1.0f, 1.0f, 1.0f},
                             core::math::vec4{1.0f, 1.0f, 1.0f, 1.0f},
                             core::math::vec4{1.0f, 1.0f, 1.0f, 1.0f}};

    assets::color texel_at(const std::vector<std::byte>& page, std::uint32_t stride, std::uint32_t x, std::uint32_t y)
    {
        assets::color texel{};
        std::memcpy(&texel, page.data() + (static_cast<std::size_t>(y) * stride + x) * 4, 4);
        return texel;
    }
} // namespace

TEST_CASE("terrain virtual texture: the layout rounds the density up to whole pages a power of two across")
{
    const auto layout = rendering_engine::terrain_virtual_layout(1000.0f, 2.0f, 128, 4);
    REQUIRE(layout.has_value());
    // 2000 texels round up to 2048: 16 pages across, five levels.
    CHECK(layout->width == 2048);
    CHECK(layout->virtual_size() == 2048);
    CHECK(layout->level_count == 5);
    CHECK(layout->uv_scale_u() == 1.0f);
    CHECK_FALSE(rendering_engine::terrain_virtual_layout(0.0f, 2.0f, 128, 4).has_value());
    CHECK_FALSE(rendering_engine::terrain_virtual_layout(1000.0f, 0.0f, 128, 4).has_value());
    CHECK_FALSE(rendering_engine::terrain_virtual_layout(100000.0f, 100.0f, 128, 4).has_value());
}

TEST_CASE("terrain virtual texture: a page blends the layers by the splat map's weights, tinted, in linear light")
{
    // The left half of the splat map weighs layer 0 alone, the right half layer 1.
    assets::image splat{2, 1, assets::color{0, 0, 0, 0}};
    splat.set_pixel(0, 0, assets::color{255, 0, 0, 0});
    splat.set_pixel(1, 0, assets::color{0, 255, 0, 0});
    layer_images layers;
    layers[0] = assets::image{4, 4, assets::color{255, 255, 255, 255}};
    layers[1] = assets::image{4, 4, assets::color{0, 0, 0, 255}};
    layer_colors colors = white;
    colors[0] = core::math::vec4{1.0f, 0.0f, 0.0f, 1.0f};
    const auto source = rendering_engine::make_terrain_composite_source(
        splat, layers, colors, core::math::vec4{8.0f, 8.0f, 8.0f, 8.0f}, 64.0f);

    const auto layout = rendering_engine::terrain_virtual_layout(64.0f, 1.0f, 16, 2);
    REQUIRE(layout.has_value());
    REQUIRE(layout->level_count == 3);
    std::vector<std::byte> page(layout->page_bytes());
    REQUIRE(rendering_engine::composite_terrain_page(*source, *layout, {0, 0, 0}, page));
    const std::uint32_t stride = layout->page_stride();
    // The page's first texels lie in the left half: layer 0, white tinted red.
    const assets::color left = texel_at(page, stride, 2, 2);
    CHECK(left.r == 255);
    CHECK(left.g == 0);
    CHECK(left.a == 255);
    // The last page of the row lies in the right half: layer 1, black.
    REQUIRE(rendering_engine::composite_terrain_page(*source, *layout, {0, 3, 0}, page));
    const assets::color right = texel_at(page, stride, stride - 3, 2);
    CHECK(right.r == 0);
    CHECK(right.g == 0);

    // Too small a buffer, or a page past the layout, writes nothing.
    std::vector<std::byte> small(layout->page_bytes() - 1);
    CHECK_FALSE(rendering_engine::composite_terrain_page(*source, *layout, {0, 0, 0}, small));
    CHECK_FALSE(rendering_engine::composite_terrain_page(*source, *layout, {3, 0, 0}, page));
}

TEST_CASE("terrain virtual texture: a layer with no albedo draws in its tint, and no splat map weighs the four alike")
{
    layer_colors colors = white;
    colors[0] = core::math::vec4{1.0f, 0.0f, 0.0f, 1.0f};
    colors[1] = core::math::vec4{0.0f, 1.0f, 0.0f, 1.0f};
    colors[2] = core::math::vec4{0.0f, 0.0f, 1.0f, 1.0f};
    colors[3] = core::math::vec4{0.0f, 0.0f, 0.0f, 1.0f};
    const auto source = rendering_engine::make_terrain_composite_source(
        assets::image{}, layer_images{}, colors, core::math::vec4{8.0f, 8.0f, 8.0f, 8.0f}, 32.0f);
    const auto layout = rendering_engine::terrain_virtual_layout(32.0f, 1.0f, 16, 2);
    REQUIRE(layout.has_value());
    std::vector<std::byte> page(layout->page_bytes());
    REQUIRE(rendering_engine::composite_terrain_page(*source, *layout, {0, 1, 1}, page));
    const assets::color texel = texel_at(page, layout->page_stride(), 5, 5);
    // A quarter of each channel's tint, in linear light: sRGB 137.
    CHECK(texel.r == texel.g);
    CHECK(texel.g == texel.b);
    CHECK(texel.r >= 136);
    CHECK(texel.r <= 138);
}

TEST_CASE("terrain virtual texture: a coarse page samples the coarser levels of a layer's chain")
{
    // A checker of single texels averages to grey at a coarse level.
    assets::image checker{64, 64, assets::color{0, 0, 0, 255}};
    for (std::uint32_t y = 0; y < 64; ++y)
    {
        for (std::uint32_t x = 0; x < 64; ++x)
        {
            if ((x + y) % 2 == 0)
            {
                checker.set_pixel(x, y, assets::color{255, 255, 255, 255});
            }
        }
    }
    layer_images layers;
    layers[0] = checker;
    const assets::image splat{1, 1, assets::color{255, 0, 0, 0}};
    // One repeat of the checker per metre: 64 layer texels per metre.
    const auto source = rendering_engine::make_terrain_composite_source(
        splat, layers, white, core::math::vec4{1.0f, 1.0f, 1.0f, 1.0f}, 64.0f);
    const auto layout = rendering_engine::terrain_virtual_layout(64.0f, 1.0f, 16, 2);
    REQUIRE(layout.has_value());
    std::vector<std::byte> page(layout->page_bytes());
    REQUIRE(rendering_engine::composite_terrain_page(*source, *layout, {2, 0, 0}, page));
    const assets::color grey = texel_at(page, layout->page_stride(), 7, 7);
    CHECK(grey.r > 100);
    CHECK(grey.r < 200);
}
