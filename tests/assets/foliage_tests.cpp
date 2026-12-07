// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <assets/foliage.hpp>
#include <assets/foliage_layer.hpp>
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

namespace
{
    constexpr std::string_view meadow_layer = R"({
        "format": "alphaengine.foliage_layer",
        "version": 1,
        "cell_size": 16,
        "area": { "min": [-50, -40], "max": [50, 40] },
        "types": [
            {
                "name": "grass",
                "levels": [ { "mesh": "quad:1x1" }, { "mesh": "quad:1x1", "lod": 2, "distance": 20 },
                            { "mesh": "quad:2x2", "distance": 30, "billboard": true,
                              "albedo": "textures/grass_card.png" } ],
                "cull_distance": 45,
                "hysteresis": 0.1,
                "albedo": "textures/grass.png",
                "color": [0.5, 0.75, 0.25],
                "roughness": 0.9,
                "alpha_cutoff": 0.4,
                "height": 0.7,
                "flutter": 0.05,
                "casts_shadow": false,
                "tint_variation": 0.2,
                "scatter": { "density": 3, "scale": [0.5, 1.5], "height": [1, 30], "max_slope": 25,
                             "layer": 2, "sink": 0.1, "seed": 9 }
            },
            { "levels": [ { "mesh": "gltf:models/rock.glb#mesh0/prim0" } ],
              "collision": { "radius": 0.6, "height": 1.2 } }
        ]
    })";

    // @p text's error, or "" when it reads.
    std::string error_of(std::string_view text)
    {
        std::string error;
        return assets::parse_foliage_layer(text, &error).has_value() ? std::string{} : error;
    }

    // The meadow with its first @p from replaced by @p to.
    std::string meadow_with(std::string_view from, std::string_view to)
    {
        std::string text{meadow_layer};
        const std::size_t at = text.find(from);
        REQUIRE(at != std::string::npos);
        text.replace(at, from.size(), to);
        return text;
    }
} // namespace

TEST_CASE("foliage layer descriptions read every setting of their types")
{
    std::string error;
    const std::optional<assets::foliage_layer> layer = assets::parse_foliage_layer(meadow_layer, &error);
    REQUIRE_MESSAGE(layer.has_value(), error);
    CHECK(layer->cell_size == doctest::Approx(16.0f));
    REQUIRE(layer->area.has_value());
    CHECK(layer->area->min.y == doctest::Approx(-40.0f));
    CHECK(layer->area->max.x == doctest::Approx(50.0f));
    REQUIRE(layer->types.size() == 2);

    const assets::foliage_layer_type& grass = layer->types[0];
    CHECK(grass.name == "grass");
    REQUIRE(grass.levels.size() == 3);
    CHECK(grass.levels[0] == assets::foliage_layer_level{"quad:1x1", 0, 0.0f});
    CHECK(grass.levels[1] == assets::foliage_layer_level{"quad:1x1", 2, 20.0f});
    CHECK(grass.levels[2] == assets::foliage_layer_level{"quad:2x2", 0, 30.0f, true, "textures/grass_card.png"});
    CHECK(grass.cull_distance == doctest::Approx(45.0f));
    CHECK(grass.hysteresis == doctest::Approx(0.1f));
    CHECK(grass.albedo == "textures/grass.png");
    CHECK(grass.color.y == doctest::Approx(0.75f));
    CHECK(grass.color.w == doctest::Approx(1.0f));
    CHECK(grass.roughness == doctest::Approx(0.9f));
    CHECK(grass.alpha_cutoff == doctest::Approx(0.4f));
    CHECK(grass.height == doctest::Approx(0.7f));
    CHECK(grass.flutter == doctest::Approx(0.05f));
    CHECK_FALSE(grass.casts_shadow);
    CHECK(grass.tint_variation == doctest::Approx(0.2f));
    REQUIRE(grass.scatter.has_value());
    CHECK(grass.scatter->type == 0);
    CHECK(grass.scatter->density == doctest::Approx(3.0f));
    CHECK(grass.scatter->min_scale == doctest::Approx(0.5f));
    CHECK(grass.scatter->max_scale == doctest::Approx(1.5f));
    CHECK(grass.scatter->min_height == doctest::Approx(1.0f));
    CHECK(grass.scatter->max_height == doctest::Approx(30.0f));
    CHECK(grass.scatter->max_slope == doctest::Approx(25.0f));
    CHECK(grass.scatter->layer == 2);
    CHECK(grass.scatter->sink == doctest::Approx(0.1f));
    CHECK(grass.scatter->seed == 9);

    // The second type takes every default, and has no rule of its own.
    const assets::foliage_layer_type& rock = layer->types[1];
    CHECK(rock.levels.size() == 1);
    CHECK(rock.cull_distance == doctest::Approx(100.0f));
    CHECK(rock.casts_shadow);
    CHECK_FALSE(rock.scatter.has_value());
    CHECK_FALSE(grass.collision.has_value());
    REQUIRE(rock.collision.has_value());
    CHECK(*rock.collision == assets::foliage_collision{0.6f, 1.2f});
    CHECK(layer->collision_layer == 0);
    const std::vector<assets::foliage_scatter_rule> rules = layer->scatter_rules();
    REQUIRE(rules.size() == 1);
    CHECK(rules[0] == *grass.scatter);
}

TEST_CASE("foliage layer descriptions say what is wrong with one that does not read")
{
    CHECK(error_of("[]") == "not a JSON object");
    CHECK(error_of(meadow_with("alphaengine.foliage_layer", "alphaengine.scene")).find("format") != std::string::npos);
    CHECK(error_of(meadow_with("\"version\": 1", "\"version\": 2")).find("version") != std::string::npos);
    CHECK(error_of(meadow_with("\"cell_size\"", "\"cell\"")) == "'cell' is not a key of the format");
    CHECK(error_of(meadow_with("\"roughness\": 0.9", "\"roughness\": 1.5")).find("type 0: 'roughness'") !=
          std::string::npos);
    CHECK(error_of(meadow_with("\"distance\": 20", "\"distance\": 0")) ==
          "type 0, level 1: its distance is not beyond the level before");
    CHECK(error_of(meadow_with("\"cull_distance\": 45", "\"cull_distance\": 15")) ==
          "type 0: 'cull_distance' is not beyond the last level's distance");
    CHECK(error_of(meadow_with("\"scale\": [0.5, 1.5]", "\"scale\": [1.5, 0.5]")).find("type 0, scatter") !=
          std::string::npos);
    CHECK(error_of(meadow_with("\"layer\": 2", "\"layer\": 4")).find("'layer'") != std::string::npos);
    CHECK(error_of(meadow_with("\"min\": [-50, -40], \"max\": [50, 40]", "\"min\": [50, -40], \"max\": [-50, 40]")) ==
          "area: 'max' is not beyond 'min' along both axes");
    CHECK(error_of(meadow_with("{ \"mesh\": \"gltf:models/rock.glb#mesh0/prim0\" }", "{ \"lod\": 1 }")) ==
          "type 1, level 0: it names no mesh");
    CHECK(error_of(meadow_with("\"radius\": 0.6", "\"radius\": 0")).find("type 1, collision: 'radius'") !=
          std::string::npos);
    CHECK(error_of(meadow_with("\"radius\": 0.6", "\"width\": 0.6")) ==
          "type 1, collision: 'width' is not a key of the format");
    CHECK(error_of(meadow_with("\"cell_size\": 16", "\"cell_size\": 16, \"collision_layer\": 32"))
              .find("'collision_layer'") != std::string::npos);
    CHECK(error_of(meadow_with("\"billboard\": true", "\"billboard\": 1")) ==
          "type 0, level 2: 'billboard' is not a boolean");
    CHECK(error_of(meadow_with("\"casts_shadow\": false", "\"casts_shadow\": \"no\"")) ==
          "type 0: 'casts_shadow' is not a boolean");
}
