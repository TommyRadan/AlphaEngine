// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cstdint>
#include <limits>
#include <vector>

#include <assets/image.hpp>
#include <assets/terrain.hpp>
#include <assets/terrain_edit.hpp>
#include <core/math/vec2.hpp>

namespace
{
    // A flat heightmap of 9 × 9 samples at @p value, over a terrain 8 m
    // across: a sample every metre, from -4 to +4.
    assets::heightmap flat(uint16_t value)
    {
        assets::heightmap heights;
        heights.resolution = 9;
        heights.samples.assign(81, value);
        return heights;
    }

    // The height of sample (@p column, @p row) in metres, for a terrain 100 m high.
    float metres(const assets::heightmap& heights, uint32_t column, uint32_t row)
    {
        return static_cast<float>(heights.at(column, row)) / 65535.0f * 100.0f;
    }

    constexpr float size = 8.0f;
    constexpr float height_scale = 100.0f;
} // namespace

TEST_CASE("terrain edit: the brush weighs 1 inside its falloff and fades to 0 at its radius")
{
    assets::terrain_brush brush{};
    brush.radius = 10.0f;
    brush.falloff = 0.5f;
    CHECK(assets::terrain_brush_weight(brush, 0.0f) == doctest::Approx(1.0f));
    CHECK(assets::terrain_brush_weight(brush, 5.0f) == doctest::Approx(1.0f));
    CHECK(assets::terrain_brush_weight(brush, 7.5f) == doctest::Approx(0.5f));
    CHECK(assets::terrain_brush_weight(brush, 10.0f) == doctest::Approx(0.0f));
    CHECK(assets::terrain_brush_weight(brush, 12.0f) == doctest::Approx(0.0f));
    brush.falloff = 0.0f;
    CHECK(assets::terrain_brush_weight(brush, 9.9f) == doctest::Approx(1.0f));
    brush.radius = 0.0f;
    CHECK(assets::terrain_brush_weight(brush, 0.0f) == doctest::Approx(0.0f));
}

TEST_CASE("terrain edit: raising and lowering move the samples under the brush, and only those")
{
    assets::heightmap heights = flat(32768);
    assets::image splat;
    assets::terrain_brush brush{};
    brush.mode = assets::terrain_brush_mode::raise;
    brush.radius = 1.5f;
    brush.falloff = 0.0f;
    brush.strength = 2.0f;

    // Centred on the sample at (1, 1) m: column 5, row 3.
    const assets::terrain_edit raised =
        assets::apply_terrain_brush(heights, splat, size, height_scale, core::math::vec2{1.0f, 1.0f}, 0.0f, brush);
    CHECK(raised.texels.empty());
    CHECK(raised.samples == assets::terrain_rect{4, 2, 7, 5});
    CHECK(metres(heights, 5, 3) == doctest::Approx(52.0f).epsilon(0.001));
    CHECK(metres(heights, 4, 2) == doctest::Approx(52.0f).epsilon(0.001)); // sqrt(2) m away, inside 1.5
    CHECK(metres(heights, 7, 3) == doctest::Approx(50.0f).epsilon(0.001)); // 2 m away
    CHECK(metres(heights, 5, 5) == doctest::Approx(50.0f).epsilon(0.001));

    brush.mode = assets::terrain_brush_mode::lower;
    brush.strength = 80.0f;
    const assets::terrain_edit lowered =
        assets::apply_terrain_brush(heights, splat, size, height_scale, core::math::vec2{1.0f, 1.0f}, 0.0f, brush);
    CHECK(lowered.samples == raised.samples);
    // Never below the terrain's bottom.
    CHECK(heights.at(5, 3) == 0);

    // A brush off the terrain, or of no radius, changes nothing.
    CHECK_FALSE(
        assets::apply_terrain_brush(heights, splat, size, height_scale, core::math::vec2{40.0f, 0.0f}, 0.0f, brush)
            .changed());
    brush.radius = 0.0f;
    CHECK_FALSE(
        assets::apply_terrain_brush(heights, splat, size, height_scale, core::math::vec2{0.0f, 0.0f}, 0.0f, brush)
            .changed());
}

TEST_CASE("terrain edit: smoothing pulls a spike towards its neighbours and flattening towards the centre's height")
{
    assets::heightmap heights = flat(0);
    heights.samples[4 * 9 + 4] = 65535; // the centre, 100 m up
    assets::image splat;
    assets::terrain_brush brush{};
    brush.mode = assets::terrain_brush_mode::smooth;
    brush.radius = 0.5f;
    brush.falloff = 0.0f;
    brush.strength = 1.0f;
    assets::apply_terrain_brush(heights, splat, size, height_scale, core::math::vec2{0.0f, 0.0f}, 0.0f, brush);
    // The mean of the 3 × 3 samples around it, as they were.
    CHECK(metres(heights, 4, 4) == doctest::Approx(100.0f / 9.0f).epsilon(0.001));

    brush.mode = assets::terrain_brush_mode::flatten;
    brush.radius = 3.0f;
    brush.strength = 0.5f;
    heights = flat(0);
    assets::apply_terrain_brush(heights, splat, size, height_scale, core::math::vec2{0.0f, 0.0f}, 40.0f, brush);
    CHECK(metres(heights, 4, 4) == doctest::Approx(20.0f).epsilon(0.001));
    CHECK(metres(heights, 2, 4) == doctest::Approx(20.0f).epsilon(0.001));
    CHECK(metres(heights, 0, 4) == doctest::Approx(0.0f));
}

TEST_CASE("terrain edit: painting moves a texel's weight to the layer, and a hole brush cuts its texels")
{
    assets::heightmap heights = flat(0);
    // 4 × 4 texels of 2 m, all on layer 0; texel (1, 1) is centred at (-1, 1) m.
    assets::image splat{4, 4, assets::color{255, 0, 0, 0}};
    assets::terrain_brush brush{};
    brush.mode = assets::terrain_brush_mode::paint;
    brush.radius = 1.0f;
    brush.falloff = 0.0f;
    brush.strength = 1.0f;
    brush.layer = 2;
    const assets::terrain_edit painted =
        assets::apply_terrain_brush(heights, splat, size, height_scale, core::math::vec2{-1.0f, 1.0f}, 0.0f, brush);
    CHECK(painted.samples.empty());
    CHECK(painted.texels == assets::terrain_rect{1, 1, 2, 2});
    const assets::color texel = splat.get_pixel(1, 1);
    CHECK(texel.r == 0);
    CHECK(texel.b == 255);
    CHECK(splat.get_pixel(2, 1).r == 255);

    brush.strength = 0.5f;
    brush.layer = 1;
    assets::apply_terrain_brush(heights, splat, size, height_scale, core::math::vec2{-1.0f, 1.0f}, 0.0f, brush);
    CHECK(splat.get_pixel(1, 1).g == 128);
    CHECK(splat.get_pixel(1, 1).b == 128);

    brush.mode = assets::terrain_brush_mode::hole;
    brush.radius = 2.5f;
    const assets::terrain_edit cut =
        assets::apply_terrain_brush(heights, splat, size, height_scale, core::math::vec2{0.0f, 0.0f}, 0.0f, brush);
    // The four texels around the centre, each sqrt(2) m from it.
    CHECK(cut.texels == assets::terrain_rect{1, 1, 3, 3});
    CHECK(assets::is_terrain_hole(splat.get_pixel(2, 2)));
    CHECK_FALSE(assets::is_terrain_hole(splat.get_pixel(0, 0)));

    // Painting a hole fills it.
    brush.mode = assets::terrain_brush_mode::paint;
    brush.radius = 0.5f;
    brush.strength = 1.0f;
    assets::apply_terrain_brush(heights, splat, size, height_scale, core::math::vec2{1.0f, -1.0f}, 0.0f, brush);
    CHECK(splat.get_pixel(2, 2).g == 255);
}

TEST_CASE("terrain edit: the collision heights cut the samples whose cells are all holes")
{
    // 5 × 5 samples over 4 × 4 cells, one texel per cell; the middle 2 × 2 cells are a hole.
    assets::heightmap heights;
    heights.resolution = 5;
    heights.samples.assign(25, 65535);
    assets::image splat{4, 4, assets::color{255, 0, 0, 0}};
    for (uint32_t y = 1; y < 3; ++y)
    {
        for (uint32_t x = 1; x < 3; ++x)
        {
            splat.set_pixel(x, y, assets::color{0, 0, 0, 0});
        }
    }
    // Only the middle sample has a hole on every side.
    CHECK(assets::is_terrain_sample_hole(splat, 5, 2, 2));
    CHECK_FALSE(assets::is_terrain_sample_hole(splat, 5, 1, 1));
    CHECK_FALSE(assets::is_terrain_sample_hole(splat, 5, 2, 0));
    CHECK_FALSE(assets::is_terrain_sample_hole(assets::image{}, 5, 2, 2));

    const assets::terrain_heightfield field{&heights, 4.0f, 10.0f};
    constexpr float none = std::numeric_limits<float>::max();
    std::vector<float> out(6 * 2, 0.0f);
    // Rows 1 and 2, columns 0 to 5: the last column is past the heightmap.
    assets::terrain_collision_heights(field, splat, assets::terrain_rect{0, 1, 6, 3}, none, out);
    CHECK(out[0] == doctest::Approx(10.0f));
    CHECK(out[2] == doctest::Approx(10.0f));
    CHECK(out[5] == none);
    CHECK(out[6 + 2] == none);
    CHECK(out[6 + 1] == doctest::Approx(10.0f));
    CHECK(out[6 + 5] == none);

    // A texel reaches the samples at the corners of its cell, and those whose cells it neighbours.
    const assets::terrain_rect reached = assets::terrain_samples_of_texels(assets::terrain_rect{1, 1, 2, 2}, 5, 4, 4);
    CHECK(reached.min_x <= 1u);
    CHECK(reached.max_x >= 3u);
    CHECK(reached.max_y <= 5u);
}
