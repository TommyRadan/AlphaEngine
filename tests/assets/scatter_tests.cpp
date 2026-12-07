// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include <assets/image.hpp>
#include <assets/scatter.hpp>
#include <assets/terrain.hpp>
#include <core/math/math.hpp>

namespace
{
    // A flat heightmap, every sample @p height.
    assets::heightmap flat(uint32_t resolution, uint16_t height)
    {
        assets::heightmap heights;
        heights.resolution = resolution;
        heights.samples.assign(static_cast<std::size_t>(resolution) * resolution, height);
        return heights;
    }

    // A heightmap rising from 0 on the -X edge to the top on the +X edge.
    assets::heightmap ramp(uint32_t resolution)
    {
        assets::heightmap heights;
        heights.resolution = resolution;
        for (uint32_t row = 0; row < resolution; ++row)
        {
            for (uint32_t column = 0; column < resolution; ++column)
            {
                heights.samples.push_back(static_cast<uint16_t>(65535u * column / (resolution - 1u)));
            }
        }
        return heights;
    }

    assets::scatter_rule regular_rule()
    {
        assets::scatter_rule rule;
        rule.spacing = 10.0f;
        rule.jitter = 0.0f;
        rule.random_yaw = false;
        return rule;
    }
} // namespace

TEST_CASE("scatter: a rule with no jitter places one copy at the centre of every cell")
{
    const assets::heightmap heights = flat(5, 32768);
    assets::scatter_surface surface;
    surface.field = assets::terrain_heightfield{&heights, 100.0f, 10.0f};
    const assets::scatter_rule rule = regular_rule();
    REQUIRE(assets::scatter_grid_size(rule, surface.field) == 10);

    const std::vector<assets::scatter_placement> placements = assets::scatter(surface, rule);
    REQUIRE(placements.size() == 100);
    // Row by row from the -X, +Y corner.
    CHECK(placements[0].position.x == doctest::Approx(-45.0f));
    CHECK(placements[0].position.y == doctest::Approx(45.0f));
    CHECK(placements[0].position.z == doctest::Approx(5.0f).epsilon(0.001));
    CHECK(placements[1].position.x == doctest::Approx(-35.0f));
    CHECK(placements[10].position.y == doctest::Approx(35.0f));
    CHECK(placements[0].normal.z == doctest::Approx(1.0f));
    CHECK(placements[0].yaw == 0.0f);
    CHECK(placements[0].scale == doctest::Approx(1.0f));

    // Jittered copies stay in their cells, and keep the spacing the jitter leaves.
    assets::scatter_rule jittered = rule;
    jittered.jitter = 0.5f;
    jittered.random_yaw = true;
    jittered.min_scale = 0.5f;
    jittered.max_scale = 2.0f;
    const std::vector<assets::scatter_placement> moved = assets::scatter(surface, jittered);
    REQUIRE(moved.size() == 100);
    for (std::size_t i = 0; i < moved.size(); ++i)
    {
        CHECK(std::abs(moved[i].position.x - placements[i].position.x) <= 2.5f + 1.0e-4f);
        CHECK(std::abs(moved[i].position.y - placements[i].position.y) <= 2.5f + 1.0e-4f);
        CHECK(moved[i].scale >= 0.5f);
        CHECK(moved[i].scale <= 2.0f);
        CHECK(moved[i].yaw >= 0.0f);
        CHECK(moved[i].yaw < core::math::two_pi);
    }
}

TEST_CASE("scatter: the same rule places the same copies, and another seed others")
{
    const assets::heightmap heights = ramp(17);
    assets::scatter_surface surface;
    surface.field = assets::terrain_heightfield{&heights, 64.0f, 20.0f};
    assets::scatter_rule rule;
    rule.spacing = 2.0f;
    rule.density = 0.5f;
    rule.seed = 7;
    const std::vector<assets::scatter_placement> first = assets::scatter(surface, rule);
    const std::vector<assets::scatter_placement> again = assets::scatter(surface, rule);
    CHECK(first == again);
    // About half of the 32 x 32 cells are kept.
    CHECK(first.size() > 400);
    CHECK(first.size() < 624);

    rule.seed = 8;
    CHECK(assets::scatter(surface, rule) != first);
    rule.density = 0.0f;
    CHECK(assets::scatter(surface, rule).empty());
}

TEST_CASE("scatter: height and slope limits keep copies off the surfaces outside them")
{
    const assets::heightmap heights = ramp(9);
    assets::scatter_surface surface;
    surface.field = assets::terrain_heightfield{&heights, 80.0f, 10.0f};
    assets::scatter_rule rule = regular_rule();
    rule.max_height = 5.0f;
    const std::vector<assets::scatter_placement> low = assets::scatter(surface, rule);
    REQUIRE_FALSE(low.empty());
    CHECK(low.size() < 64);
    for (const assets::scatter_placement& placement : low)
    {
        CHECK(placement.position.x < 0.0f);
        CHECK(placement.position.z <= 5.0f);
    }

    // The ramp leans about 7 degrees: a rule for level ground only places nothing on it.
    rule = regular_rule();
    rule.max_slope = 5.0f;
    CHECK(assets::scatter(surface, rule).empty());
    rule.max_slope = 10.0f;
    CHECK(assets::scatter(surface, rule).size() == 64);
    rule.min_slope = 10.0f;
    rule.max_slope = 90.0f;
    CHECK(assets::scatter(surface, rule).empty());

    // A sink lowers each copy.
    rule = regular_rule();
    rule.sink = 0.25f;
    const std::vector<assets::scatter_placement> sunk = assets::scatter(surface, rule);
    CHECK(sunk[0].position.z == doctest::Approx(surface.field.height(-35.0f, 35.0f) - 0.25f));
}

TEST_CASE("scatter: the splat map's layers and the mask scale the density, and holes take no copy")
{
    const assets::heightmap heights = flat(5, 0);
    // The -X half all layer 0, the +X half all layer 1, the -X, +Y texel a hole.
    assets::image splat{2, 2, assets::color{255, 0, 0, 0}};
    splat.set_pixel(1, 0, assets::color{0, 255, 0, 0});
    splat.set_pixel(1, 1, assets::color{0, 255, 0, 0});
    splat.set_pixel(0, 0, assets::color{0, 0, 0, 0});
    assets::scatter_surface surface;
    surface.field = assets::terrain_heightfield{&heights, 100.0f, 10.0f};
    surface.splat = &splat;

    assets::scatter_rule rule = regular_rule();
    // Every layer allows copies: all but the hole's quarter.
    CHECK(assets::scatter(surface, rule).size() == 75);
    // Layer 1 alone: the +X half.
    rule.layer_weights = core::math::vec4{0.0f, 1.0f, 0.0f, 0.0f};
    const std::vector<assets::scatter_placement> second = assets::scatter(surface, rule);
    CHECK(second.size() == 50);
    CHECK(std::all_of(second.begin(),
                      second.end(),
                      [](const assets::scatter_placement& placement) { return placement.position.x > 0.0f; }));
    // Layer 0 alone: the -X, -Y quarter.
    rule.layer_weights = core::math::vec4{1.0f, 0.0f, 0.0f, 0.0f};
    CHECK(assets::scatter(surface, rule).size() == 25);

    // A mask black on its +Y half leaves the -Y half.
    assets::image mask{1, 2, assets::color{255, 255, 255, 255}};
    mask.set_pixel(0, 0, assets::color{0, 0, 0, 255});
    surface.splat = nullptr;
    surface.mask = &mask;
    rule.layer_weights = core::math::vec4{1.0f, 1.0f, 1.0f, 1.0f};
    const std::vector<assets::scatter_placement> masked = assets::scatter(surface, rule);
    CHECK(masked.size() == 50);
    CHECK(std::all_of(masked.begin(),
                      masked.end(),
                      [](const assets::scatter_placement& placement) { return placement.position.y < 0.0f; }));
}

TEST_CASE("scatter: placing the cells an edit reaches again gives what placing every cell gives")
{
    assets::heightmap heights = ramp(33);
    assets::scatter_surface surface;
    surface.field = assets::terrain_heightfield{&heights, 64.0f, 8.0f};
    assets::scatter_rule rule;
    rule.spacing = 2.0f;
    rule.density = 0.7f;
    rule.max_height = 5.0f;
    rule.seed = 3;
    const uint32_t grid = assets::scatter_grid_size(rule, surface.field);
    REQUIRE(grid == 32);

    // Samples 10..12 across and 4..6 down, raised to the top.
    for (uint32_t row = 4; row < 7; ++row)
    {
        for (uint32_t column = 10; column < 13; ++column)
        {
            heights.samples[row * 33u + column] = 65535;
        }
    }
    const assets::scatter_cells_rect cells = assets::scatter_cells_of_samples(rule, surface.field, 10, 4, 13, 7);
    // The samples lie 20..24 m from the -X edge and 8..12 m from the +Y edge, two samples (4 m) further either way.
    CHECK(cells == assets::scatter_cells_rect{8, 2, 15, 9});
    CHECK(assets::scatter_cells_over(rule, surface.field, 100.0f, 100.0f, 200.0f, 200.0f).empty());

    // Cells outside the rectangle place as before; together they place what the whole grid does.
    std::vector<assets::scatter_placement> pieced;
    assets::scatter_cells(surface, rule, assets::scatter_cells_rect{0, 0, grid, cells.min_y}, pieced);
    assets::scatter_cells(surface, rule, assets::scatter_cells_rect{0, cells.min_y, cells.min_x, cells.max_y}, pieced);
    assets::scatter_cells(surface, rule, cells, pieced);
    assets::scatter_cells(
        surface, rule, assets::scatter_cells_rect{cells.max_x, cells.min_y, grid, cells.max_y}, pieced);
    assets::scatter_cells(surface, rule, assets::scatter_cells_rect{0, cells.max_y, grid, grid}, pieced);
    std::vector<assets::scatter_placement> whole = assets::scatter(surface, rule);
    const auto order = [](const assets::scatter_placement& a, const assets::scatter_placement& b)
    { return a.position.y != b.position.y ? a.position.y > b.position.y : a.position.x < b.position.x; };
    std::sort(pieced.begin(), pieced.end(), order);
    std::sort(whole.begin(), whole.end(), order);
    CHECK(pieced == whole);
}

TEST_CASE("scatter: a copy's matrix scales, turns and leans it onto the surface")
{
    assets::scatter_placement placement;
    placement.position = core::math::vec3{1.0f, 2.0f, 3.0f};
    placement.scale = 2.0f;
    placement.yaw = core::math::half_pi;
    placement.normal = core::math::normalize(core::math::vec3{1.0f, 0.0f, 1.0f});

    const core::math::mat4 upright = assets::scatter_transform(placement, 0.0f);
    const core::math::vec4 x_axis = upright * core::math::vec4{1.0f, 0.0f, 0.0f, 0.0f};
    CHECK(x_axis.x == doctest::Approx(0.0f).epsilon(1.0e-5));
    CHECK(x_axis.y == doctest::Approx(2.0f));
    const core::math::vec4 origin = upright * core::math::vec4{0.0f, 0.0f, 0.0f, 1.0f};
    CHECK(origin.x == doctest::Approx(1.0f));
    CHECK(origin.z == doctest::Approx(3.0f));

    const core::math::mat4 leant = assets::scatter_transform(placement, 1.0f);
    const core::math::vec4 up = leant * core::math::vec4{0.0f, 0.0f, 1.0f, 0.0f};
    CHECK(up.x == doctest::Approx(2.0f * placement.normal.x));
    CHECK(up.z == doctest::Approx(2.0f * placement.normal.z));
}

TEST_CASE("scatter: baked placements read back as they were written, and other bytes do not")
{
    std::vector<assets::scatter_placement> placements(3);
    placements[1].position = core::math::vec3{-1.5f, 2.25f, 100.0f};
    placements[1].normal = core::math::vec3{0.0f, 0.6f, 0.8f};
    placements[1].yaw = 1.25f;
    placements[2].scale = 0.5f;
    const std::vector<std::byte> bytes = assets::encode_scatter_placements(placements);
    CHECK(bytes.size() == 12u + 3u * 32u);
    std::string error;
    const std::optional<std::vector<assets::scatter_placement>> read = assets::decode_scatter_placements(bytes, error);
    REQUIRE(read.has_value());
    CHECK(*read == placements);

    std::vector<std::byte> cut = bytes;
    cut.pop_back();
    CHECK_FALSE(assets::decode_scatter_placements(cut, error).has_value());
    CHECK_FALSE(error.empty());
    std::vector<std::byte> wrong = bytes;
    wrong[0] = std::byte{'X'};
    CHECK_FALSE(assets::decode_scatter_placements(wrong, error).has_value());
}
