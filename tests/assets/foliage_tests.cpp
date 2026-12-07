// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include <assets/foliage.hpp>
#include <assets/image.hpp>
#include <assets/terrain.hpp>
#include <core/math/math.hpp>

namespace
{
    // A flat ground at height 2 everywhere, covered by layer 0 for x < 0 and
    // by layer 1 elsewhere, with no ground past 100 metres from the origin.
    bool flat_ground(float x, float y, assets::foliage_ground& ground)
    {
        if (std::abs(x) > 100.0f || std::abs(y) > 100.0f)
        {
            return false;
        }
        ground.height = 2.0f;
        ground.normal = core::math::vec3{0.0f, 0.0f, 1.0f};
        ground.layers = x < 0.0f ? core::math::vec4{1.0f, 0.0f, 0.0f, 0.0f} : core::math::vec4{0.0f, 1.0f, 0.0f, 0.0f};
        return true;
    }

    // A heightmap of @p resolution samples a side rising evenly along X.
    assets::heightmap ramp(uint32_t resolution)
    {
        assets::heightmap heights;
        heights.resolution = resolution;
        heights.samples.resize(static_cast<std::size_t>(resolution) * resolution);
        for (uint32_t row = 0; row < resolution; ++row)
        {
            for (uint32_t column = 0; column < resolution; ++column)
            {
                heights.samples[static_cast<std::size_t>(row) * resolution + column] =
                    static_cast<uint16_t>(65535u * column / (resolution - 1));
            }
        }
        return heights;
    }
} // namespace

TEST_CASE("foliage scatters a rule's plants at its density, within its limits")
{
    assets::foliage_scatter_rule rule;
    rule.type = 3;
    rule.density = 0.5f;
    rule.min_scale = 0.5f;
    rule.max_scale = 1.5f;
    rule.sink = 0.25f;
    const assets::foliage_area area{core::math::vec2{-40.0f, -40.0f}, core::math::vec2{40.0f, 40.0f}};
    const std::vector<assets::foliage_instance> plants =
        assets::scatter_foliage(flat_ground, std::span{&rule, 1}, area);

    // One candidate a cell, every one standing on this ground: 0.5 a square
    // metre over 6400, give or take the cells the area's edges cut.
    CHECK(plants.size() > 3000);
    CHECK(plants.size() < 3400);
    for (const assets::foliage_instance& plant : plants)
    {
        CHECK(plant.type == 3);
        CHECK(plant.position.x >= -40.0f);
        CHECK(plant.position.x < 40.0f);
        CHECK(plant.position.y >= -40.0f);
        CHECK(plant.position.y < 40.0f);
        CHECK(plant.position.z == doctest::Approx(1.75f));
        CHECK(plant.scale >= 0.5f);
        CHECK(plant.scale <= 1.5f);
        CHECK(plant.yaw >= 0.0f);
        CHECK(plant.yaw < 2.0f * core::math::pi);
    }
}

TEST_CASE("foliage scatters the same plants over a part of an area as over the whole")
{
    assets::foliage_scatter_rule rule;
    rule.density = 1.0f;
    rule.seed = 7;
    const std::vector<assets::foliage_instance> whole = assets::scatter_foliage(
        flat_ground, std::span{&rule, 1}, {core::math::vec2{-20.0f, -20.0f}, core::math::vec2{20.0f, 20.0f}});
    const std::vector<assets::foliage_instance> part = assets::scatter_foliage(
        flat_ground, std::span{&rule, 1}, {core::math::vec2{-5.5f, 3.25f}, core::math::vec2{7.0f, 12.0f}});
    REQUIRE_FALSE(part.empty());
    for (const assets::foliage_instance& plant : part)
    {
        CHECK(std::find(whole.begin(), whole.end(), plant) != whole.end());
    }

    // Another seed places other plants.
    rule.seed = 8;
    const std::vector<assets::foliage_instance> reseeded = assets::scatter_foliage(
        flat_ground, std::span{&rule, 1}, {core::math::vec2{-20.0f, -20.0f}, core::math::vec2{20.0f, 20.0f}});
    CHECK(reseeded != whole);
}

TEST_CASE("foliage scatters a layer's plants where the layer covers the ground")
{
    assets::foliage_scatter_rule rule;
    rule.density = 1.0f;
    rule.layer = 1;
    const std::vector<assets::foliage_instance> plants = assets::scatter_foliage(
        flat_ground, std::span{&rule, 1}, {core::math::vec2{-30.0f, -30.0f}, core::math::vec2{30.0f, 30.0f}});
    REQUIRE(plants.size() > 1000);
    for (const assets::foliage_instance& plant : plants)
    {
        CHECK(plant.position.x >= 0.0f);
    }
}

TEST_CASE("foliage keeps off ground that is too high, too low or too steep")
{
    const assets::heightmap heights = ramp(65);
    // 64 metres across and 32 high: the ground rises 0.5 metres a metre,
    // some 26.6 degrees, from -32 to +32 along X.
    const assets::terrain_heightfield field{&heights, 64.0f, 32.0f};
    const assets::foliage_surface surface = assets::terrain_foliage_surface(field, nullptr);

    assets::foliage_scatter_rule rule;
    rule.density = 2.0f;
    rule.min_height = 8.0f;
    rule.max_height = 20.0f;
    const assets::foliage_area area{core::math::vec2{-40.0f, -40.0f}, core::math::vec2{40.0f, 40.0f}};
    std::vector<assets::foliage_instance> plants = assets::scatter_foliage(surface, std::span{&rule, 1}, area);
    REQUIRE_FALSE(plants.empty());
    for (const assets::foliage_instance& plant : plants)
    {
        // On the terrain alone, between its heights.
        CHECK(std::abs(plant.position.x) <= 32.0f);
        CHECK(std::abs(plant.position.y) <= 32.0f);
        CHECK(plant.position.z >= 8.0f);
        CHECK(plant.position.z <= 20.0f);
        CHECK(plant.position.z == doctest::Approx(field.height(plant.position.x, plant.position.y)));
    }

    // Steeper than 20 degrees: nothing stands on it.
    rule.max_slope = 20.0f;
    CHECK(assets::scatter_foliage(surface, std::span{&rule, 1}, area).empty());
    rule.max_slope = 30.0f;
    CHECK_FALSE(assets::scatter_foliage(surface, std::span{&rule, 1}, area).empty());
}

TEST_CASE("foliage keeps out of a terrain's holes and follows its splat layers")
{
    const assets::heightmap heights = ramp(17);
    const assets::terrain_heightfield field{&heights, 32.0f, 0.0f};
    // A splat map of 4 x 4 texels: its first column (the terrain's -X
    // quarter) a hole, the rest wholly layer 2.
    assets::image splat(4, 4, assets::color{0, 0, 255, 0});
    for (uint32_t row = 0; row < 4; ++row)
    {
        splat.set_pixel(0, row, assets::color{0, 0, 0, 0});
    }
    const assets::foliage_surface surface = assets::terrain_foliage_surface(field, &splat);

    assets::foliage_scatter_rule rule;
    rule.density = 2.0f;
    const assets::foliage_area area{core::math::vec2{-16.0f, -16.0f}, core::math::vec2{16.0f, 16.0f}};
    const std::vector<assets::foliage_instance> anywhere = assets::scatter_foliage(surface, std::span{&rule, 1}, area);
    REQUIRE_FALSE(anywhere.empty());
    for (const assets::foliage_instance& plant : anywhere)
    {
        CHECK(plant.position.x >= -8.0f);
    }

    rule.layer = 2;
    CHECK(assets::scatter_foliage(surface, std::span{&rule, 1}, area).size() == anywhere.size());
    rule.layer = 0;
    CHECK(assets::scatter_foliage(surface, std::span{&rule, 1}, area).empty());
}

TEST_CASE("foliage scatters nothing for a rule it cannot place")
{
    assets::foliage_scatter_rule rule;
    rule.density = 0.0f;
    const assets::foliage_area area{core::math::vec2{-10.0f, -10.0f}, core::math::vec2{10.0f, 10.0f}};
    CHECK(assets::scatter_foliage(flat_ground, std::span{&rule, 1}, area).empty());
    // A grid of more cells than a scatter tests.
    rule.density = 1.0e6f;
    CHECK(assets::scatter_foliage(flat_ground, std::span{&rule, 1}, area).empty());
}

TEST_CASE("foliage erases the plants within a brush")
{
    std::vector<assets::foliage_instance> plants{
        {core::math::vec3{0.0f, 0.0f, 0.0f}, 0.0f, 1.0f, 0},
        {core::math::vec3{1.0f, 1.0f, 5.0f}, 0.0f, 1.0f, 1},
        {core::math::vec3{3.0f, 0.0f, 0.0f}, 0.0f, 1.0f, 0},
        {core::math::vec3{-1.0f, 0.5f, 0.0f}, 0.0f, 1.0f, 0},
    };
    CHECK(assets::erase_foliage(plants, core::math::vec2{0.0f, 0.0f}, 2.0f, 1u) == 1);
    CHECK(plants.size() == 3);
    CHECK(assets::erase_foliage(plants, core::math::vec2{0.0f, 0.0f}, 2.0f) == 2);
    REQUIRE(plants.size() == 1);
    CHECK(plants[0].position.x == 3.0f);
}

TEST_CASE("foliage files keep every plant")
{
    std::vector<assets::foliage_instance> plants;
    for (uint32_t i = 0; i < 100; ++i)
    {
        const auto f = static_cast<float>(i);
        plants.push_back({core::math::vec3{f, -f * 0.5f, f * 0.25f}, f * 0.01f, 1.0f + f * 0.001f, i % 3});
    }
    const std::vector<std::byte> bytes = assets::encode_foliage(plants);
    CHECK(bytes.size() == 12 + 100 * 24);
    std::string error;
    const std::optional<std::vector<assets::foliage_instance>> read = assets::decode_foliage(bytes, error);
    REQUIRE(read.has_value());
    CHECK(*read == plants);

    // Cut short, or not a foliage file.
    const std::vector<std::byte> short_bytes(bytes.begin(), bytes.end() - 1);
    CHECK_FALSE(assets::decode_foliage(short_bytes, error).has_value());
    CHECK(error.find("fewer") != std::string::npos);
    std::vector<std::byte> other = bytes;
    other[0] = std::byte{'X'};
    CHECK_FALSE(assets::decode_foliage(other, error).has_value());
    CHECK(error == "not a foliage file");
}
