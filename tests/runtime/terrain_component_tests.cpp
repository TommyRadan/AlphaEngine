// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <nlohmann/json.hpp>

#include <assets/image.hpp>
#include <assets/terrain.hpp>
#include <core/math/math.hpp>
#include <rendering_engine/render_world.hpp>
#include <runtime/components/terrain_component.hpp>
#include <runtime/node.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_manager.hpp>
#include <runtime/scene_serializer.hpp>
#include <tests/support/material_fixture.hpp>

namespace
{
    // A 3 x 3 heightmap rising from 0 on the -X edge to the top on the +X
    // edge.
    assets::heightmap slope()
    {
        assets::heightmap heights;
        heights.resolution = 3;
        heights.samples = {0, 32768, 65535, 0, 32768, 65535, 0, 32768, 65535};
        return heights;
    }

    // A 2 x 2 splat map whose -X, +Y texel is a hole.
    assets::image holed_splat()
    {
        assets::image splat{2, 2, assets::color{255, 0, 0, 0}};
        splat.set_pixel(0, 0, assets::color{0, 0, 0, 0});
        return splat;
    }

    std::string raw_file(const assets::heightmap& heights)
    {
        const std::vector<std::byte> bytes = assets::encode_heightmap(heights, "slope.r16");
        return std::string{reinterpret_cast<const char*>(bytes.data()), bytes.size()};
    }

    constexpr std::string_view k_terrain_scene = R"({
    "format": "alphaengine.scene",
    "version": 3,
    "nodes": [
        {
            "id": 1,
            "name": "ground",
            "parent": null,
            "active": true,
            "transform": {"position": [0, 0, 0], "rotation": [1, 0, 0, 0], "scale": [1, 1, 1]},
            "components": [
                {"type": "terrain", "fields": {"heightmap": "terrain/slope.r16", "size": 100, "height_scale": 10,
                                               "layer1_color": [0.5, 0.25, 1, 1],
                                               "layer_scale": [4, 8, 16, 32],
                                               "layer_roughness": [0.5, 0.6, 0.7, 0.8],
                                               "lod_distance": 3, "casts_shadow": false}}
            ]
        }
    ]
})";
} // namespace

TEST_CASE("terrain component: the queries read the surface where its node places it, and nothing in a hole")
{
    rendering_engine::render_world world;
    runtime::scene_manager scenes{world};
    scenes.init();
    runtime::scene& scene = scenes.persistent_scene();

    runtime::node& owner = scene.create_node(core::string_id{"ground"});
    owner.transform.set_position(core::math::vec3{1000.0f, 0.0f, 50.0f});
    scene.propagate_transforms();
    runtime::terrain_component terrain;
    terrain.size = 100.0f;
    terrain.height_scale = 10.0f;
    terrain.set_heightmap(slope());
    runtime::terrain_component* attached = owner.add_component(std::move(terrain));
    REQUIRE(attached != nullptr);

    // The -X edge at the node's height, the +X edge 10 m above it, halfway between at the middle.
    REQUIRE(attached->height_at(owner, 950.0f, 0.0f).has_value());
    CHECK(*attached->height_at(owner, 950.0f, 0.0f) == doctest::Approx(50.0f));
    CHECK(*attached->height_at(owner, 1050.0f, 20.0f) == doctest::Approx(60.0f));
    CHECK(*attached->height_at(owner, 1000.0f, -30.0f) == doctest::Approx(55.0f).epsilon(0.001));
    CHECK_FALSE(attached->height_at(owner, 900.0f, 0.0f).has_value());
    const core::math::vec3 normal = attached->normal_at(owner, 1000.0f, 0.0f);
    CHECK(normal.x < 0.0f);
    CHECK(normal.z > 0.9f);

    // The splat map's -X, +Y texel is a hole.
    CHECK_FALSE(attached->has_holes());
    attached->set_splat_map(holed_splat());
    CHECK(attached->has_holes());
    CHECK(attached->is_hole(-25.0f, 25.0f));
    CHECK_FALSE(attached->is_hole(25.0f, 25.0f));
    CHECK_FALSE(attached->height_at(owner, 975.0f, 25.0f).has_value());
    CHECK(attached->height_at(owner, 1025.0f, 25.0f).has_value());

    // Turned a quarter about Z, the slope rises along the world's +Y.
    owner.transform.set_quaternion(core::math::quat_from_basis(
        core::math::vec3{0.0f, 1.0f, 0.0f}, core::math::vec3{-1.0f, 0.0f, 0.0f}, core::math::vec3{0.0f, 0.0f, 1.0f}));
    scene.propagate_transforms();
    CHECK(*attached->height_at(owner, 1000.0f, 50.0f) == doctest::Approx(60.0f).epsilon(0.001));
    CHECK(*attached->height_at(owner, 1000.0f, -50.0f) == doctest::Approx(50.0f).epsilon(0.001));

    // A clone carries the maps and settings, and builds its own tiles.
    const runtime::terrain_component copy = attached->clone();
    CHECK(copy.size == doctest::Approx(100.0f));
    CHECK(copy.heightmap().samples == slope().samples);
    CHECK(copy.has_holes());
    CHECK(copy.tile_count() == 0);
    scenes.quit();
}

TEST_CASE("terrain component: a scene file reads its heightmap and saves its settings")
{
    tests::mounted_content content;
    content.write("terrain/slope.r16", raw_file(slope()));
    const std::optional<runtime::scene_document> document = runtime::scene_document::parse(k_terrain_scene);
    REQUIRE(document.has_value());

    rendering_engine::render_world world;
    runtime::scene_manager scenes{world};
    scenes.init();
    runtime::scene& scene = scenes.persistent_scene();
    runtime::instantiate(*document, scene.root);

    runtime::node* ground = scene.find(core::string_id{"ground"});
    REQUIRE(ground != nullptr);
    const runtime::terrain_component* terrain = ground->get_component<runtime::terrain_component>();
    REQUIRE(terrain != nullptr);
    CHECK(terrain->heightmap().resolution == 3);
    CHECK(terrain->heightmap_reference() == "terrain/slope.r16");
    CHECK(terrain->size == doctest::Approx(100.0f));
    CHECK(terrain->height_scale == doctest::Approx(10.0f));
    CHECK(terrain->layers().colors[1].y == doctest::Approx(0.25f));
    CHECK(terrain->layers().scale.w == doctest::Approx(32.0f));
    CHECK(terrain->layers().roughness.x == doctest::Approx(0.5f));
    CHECK(terrain->lod_distance == doctest::Approx(3.0f));
    CHECK_FALSE(terrain->casts_shadow);
    CHECK(*terrain->height_at(*ground, 50.0f, 0.0f) == doctest::Approx(10.0f));

    const nlohmann::json saved = nlohmann::json::parse(runtime::save_scene(scene).to_string());
    const nlohmann::json& component = saved["nodes"][0]["components"][0];
    CHECK(component["type"] == "terrain");
    const nlohmann::json& fields = component["fields"];
    CHECK(fields["heightmap"] == "terrain/slope.r16");
    CHECK(fields["splat_map"] == "");
    CHECK(fields["size"].get<double>() == doctest::Approx(100.0));
    CHECK(fields["layer1_color"][2].get<double>() == doctest::Approx(1.0));
    CHECK(fields["layer_scale"][1].get<double>() == doctest::Approx(8.0));
    CHECK(fields["casts_shadow"] == false);
    scenes.quit();
}
