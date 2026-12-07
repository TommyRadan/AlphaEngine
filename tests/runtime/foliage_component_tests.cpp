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

#include <assets/foliage.hpp>
#include <assets/foliage_layer.hpp>
#include <assets/terrain.hpp>
#include <core/math/math.hpp>
#include <rendering_engine/render_world.hpp>
#include <runtime/components/foliage_component.hpp>
#include <runtime/components/terrain_component.hpp>
#include <runtime/node.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_manager.hpp>
#include <runtime/scene_serializer.hpp>
#include <tests/support/material_fixture.hpp>

namespace
{
    // One type of grass, scattered a plant to every 4 square metres over
    // 40 x 20 metres of level ground where it has no terrain.
    constexpr std::string_view k_meadow = R"({
        "format": "alphaengine.foliage_layer",
        "version": 1,
        "cell_size": 8,
        "area": { "min": [-20, -10], "max": [20, 10] },
        "types": [
            {
                "name": "grass",
                "levels": [ { "mesh": "quad:1x1" } ],
                "cull_distance": 30,
                "scatter": { "density": 0.25, "scale": [0.5, 1.5], "seed": 3 }
            }
        ]
    })";

    constexpr std::string_view k_foliage_scene = R"({
    "format": "alphaengine.scene",
    "version": 3,
    "nodes": [
        {
            "id": 1,
            "name": "meadow",
            "parent": null,
            "active": true,
            "transform": {"position": [0, 0, 0], "rotation": [1, 0, 0, 0], "scale": [1, 1, 1]},
            "components": [
                {"type": "foliage", "fields": {"layer": "foliage/meadow.foliage.json",
                                               "instances": "foliage/meadow.foliage",
                                               "wind_direction": [0, 1], "wind_strength": 0.4,
                                               "wind_frequency": 0.25}}
            ]
        }
    ]
})";

    assets::foliage_layer meadow()
    {
        std::string error;
        std::optional<assets::foliage_layer> layer = assets::parse_foliage_layer(k_meadow, &error);
        REQUIRE_MESSAGE(layer.has_value(), error);
        return *layer;
    }

    // A 3 x 3 heightmap rising from 0 on the -X edge to the top on the +X
    // edge, or, with @p flat, level at half its height.
    assets::heightmap slope(bool flat = false)
    {
        assets::heightmap heights;
        heights.resolution = 3;
        heights.samples = flat ? std::vector<uint16_t>(9, 32768)
                               : std::vector<uint16_t>{0, 32768, 65535, 0, 32768, 65535, 0, 32768, 65535};
        return heights;
    }

    std::string bytes_of(const std::vector<std::byte>& bytes)
    {
        return std::string{reinterpret_cast<const char*>(bytes.data()), bytes.size()};
    }
} // namespace

TEST_CASE("foliage component: a scene file reads its layer, its plants and its wind, and saves them")
{
    const std::vector<assets::foliage_instance> plants{{core::math::vec3{1.0f, 2.0f, 0.0f}, 0.5f, 1.25f, 0},
                                                       {core::math::vec3{-3.0f, 4.0f, 0.0f}, 1.0f, 0.75f, 0}};
    tests::mounted_content content;
    content.write("foliage/meadow.foliage.json", k_meadow);
    content.write("foliage/meadow.foliage", bytes_of(assets::encode_foliage(plants)));
    const std::optional<runtime::scene_document> document = runtime::scene_document::parse(k_foliage_scene);
    REQUIRE(document.has_value());

    rendering_engine::render_world world;
    runtime::scene_manager scenes{world};
    scenes.init();
    runtime::scene& scene = scenes.persistent_scene();
    runtime::instantiate(*document, scene.root);

    runtime::node* owner = scene.find(core::string_id{"meadow"});
    REQUIRE(owner != nullptr);
    runtime::foliage_component* foliage = owner->get_component<runtime::foliage_component>();
    REQUIRE(foliage != nullptr);
    CHECK(foliage->layer_reference() == "foliage/meadow.foliage.json");
    REQUIRE(foliage->layer().types.size() == 1);
    CHECK(foliage->layer().cell_size == doctest::Approx(8.0f));
    CHECK(foliage->instances_reference() == "foliage/meadow.foliage");
    CHECK(foliage->instances() == plants);
    CHECK(foliage->wind.direction.y == doctest::Approx(1.0f));
    CHECK(foliage->wind.strength == doctest::Approx(0.4f));
    CHECK(foliage->wind.frequency == doctest::Approx(0.25f));

    // Plants read from a file are not scattered over them.
    foliage->extract(*owner);
    CHECK(foliage->instances() == plants);

    const nlohmann::json saved = nlohmann::json::parse(runtime::save_scene(scene).to_string());
    const nlohmann::json& component = saved["nodes"][0]["components"][0];
    CHECK(component["type"] == "foliage");
    const nlohmann::json& fields = component["fields"];
    CHECK(fields["layer"] == "foliage/meadow.foliage.json");
    CHECK(fields["instances"] == "foliage/meadow.foliage");
    CHECK(fields["wind_direction"][1].get<double>() == doctest::Approx(1.0));
    CHECK(fields["wind_strength"].get<double>() == doctest::Approx(0.4));

    // A file that does not read leaves what the layer had.
    CHECK_FALSE(foliage->set_layer("foliage/missing.foliage.json", nullptr));
    CHECK(foliage->layer().types.size() == 1);
    content.write("foliage/broken.foliage", "AFOL");
    CHECK_FALSE(foliage->set_instances("foliage/broken.foliage", nullptr));
    CHECK(foliage->instances() == plants);
    scenes.quit();
}

TEST_CASE("foliage component: its rules scatter the plants over its area, or over the terrain on its node")
{
    rendering_engine::render_world world;
    runtime::scene_manager scenes{world};
    scenes.init();
    runtime::scene& scene = scenes.persistent_scene();

    // With no terrain, the rules scatter over the layer's area on level
    // ground, at the first extraction.
    runtime::node& field = scene.create_node(core::string_id{"field"});
    runtime::foliage_component made;
    made.set_layer(meadow());
    runtime::foliage_component* foliage = field.add_component(std::move(made));
    REQUIRE(foliage != nullptr);
    CHECK(foliage->instances().empty());
    foliage->extract(field);
    const std::size_t placed = foliage->instances().size();
    CHECK(placed > 150);
    CHECK(placed < 250);
    for (const assets::foliage_instance& plant : foliage->instances())
    {
        CHECK(plant.position.x >= -20.0f);
        CHECK(plant.position.x <= 20.0f);
        CHECK(plant.position.y >= -10.0f);
        CHECK(plant.position.y <= 10.0f);
        CHECK(plant.position.z == doctest::Approx(0.0f));
        CHECK(plant.scale >= 0.5f);
        CHECK(plant.scale <= 1.5f);
    }
    CHECK(foliage->instances_reference().empty());

    // Plants set in code stay; clearing them scatters the rules again.
    foliage->set_instances(std::vector<assets::foliage_instance>{assets::foliage_instance{}});
    foliage->extract(field);
    CHECK(foliage->instances().size() == 1);
    const runtime::foliage_component copy = foliage->clone();
    CHECK(copy.instances().size() == 1);
    CHECK(copy.layer().types.size() == 1);
    REQUIRE(foliage->set_instances(std::string{}, nullptr));
    foliage->extract(field);
    CHECK(foliage->instances().size() == placed);

    // Over a terrain on the same node, the plants stand on its surface,
    // where the node places it, within the layer's area.
    runtime::node& hill = scene.create_node(core::string_id{"hill"});
    hill.transform.set_position(core::math::vec3{500.0f, 0.0f, 7.0f});
    scene.propagate_transforms();
    runtime::terrain_component ground;
    ground.size = 30.0f;
    ground.height_scale = 6.0f;
    ground.set_heightmap(slope());
    runtime::terrain_component* terrain = hill.add_component(std::move(ground));
    REQUIRE(terrain != nullptr);
    runtime::foliage_component cover;
    cover.set_layer(meadow());
    runtime::foliage_component* grass = hill.add_component(std::move(cover));
    REQUIRE(grass != nullptr);
    grass->extract(hill);
    REQUIRE_FALSE(grass->instances().empty());
    for (const assets::foliage_instance& plant : grass->instances())
    {
        CHECK(plant.position.x >= -15.0f);
        CHECK(plant.position.x <= 15.0f);
        CHECK(plant.position.y >= -10.0f);
        CHECK(plant.position.y <= 10.0f);
        const std::optional<float> height = terrain->height_at(hill, 500.0f + plant.position.x, plant.position.y);
        REQUIRE(height.has_value());
        CHECK(plant.position.z + 7.0f == doctest::Approx(*height).epsilon(0.001));
    }

    // Setting the terrain's heightmap again scatters the plants again.
    terrain->set_heightmap(slope(true));
    grass->extract(hill);
    REQUIRE_FALSE(grass->instances().empty());
    for (const assets::foliage_instance& plant : grass->instances())
    {
        CHECK(plant.position.z == doctest::Approx(3.0f).epsilon(0.001));
    }
    CHECK(grass->scatter(hill) == grass->instances().size());
    scenes.quit();
}

TEST_CASE("foliage component: a brush paints and erases a type's plants, and saving writes them to their file")
{
    tests::mounted_content content;
    rendering_engine::render_world world;
    runtime::scene_manager scenes{world};
    scenes.init();
    runtime::scene& scene = scenes.persistent_scene();

    runtime::node& hill = scene.create_node(core::string_id{"hill"});
    runtime::terrain_component ground;
    ground.size = 30.0f;
    ground.height_scale = 6.0f;
    ground.set_heightmap(slope());
    runtime::terrain_component* terrain = hill.add_component(std::move(ground));
    REQUIRE(terrain != nullptr);
    runtime::foliage_component cover;
    cover.set_layer(meadow());
    cover.set_instances(std::vector<assets::foliage_instance>{}, "foliage/painted.foliage");
    runtime::foliage_component* grass = hill.add_component(std::move(cover));
    REQUIRE(grass != nullptr);

    // A brush places the type's plants within its disc, on the terrain,
    // and painting the same spot again places the same plants.
    const core::math::vec2 centre{4.0f, 1.0f};
    const std::size_t placed = grass->paint(hill, centre, 5.0f, 0);
    CHECK(placed > 5);
    REQUIRE(grass->instances().size() == placed);
    for (const assets::foliage_instance& plant : grass->instances())
    {
        const float dx = plant.position.x - centre.x;
        const float dy = plant.position.y - centre.y;
        CHECK(dx * dx + dy * dy <= 25.0f + 1e-3f);
        const std::optional<float> height = terrain->height_at(hill, plant.position.x, plant.position.y);
        REQUIRE(height.has_value());
        CHECK(plant.position.z == doctest::Approx(*height).epsilon(0.001));
    }
    const std::vector<assets::foliage_instance> first = grass->instances();
    CHECK(grass->paint(hill, centre, 5.0f, 0) == placed);
    CHECK(grass->instances() == first);
    const std::size_t beside = grass->paint(hill, core::math::vec2{-8.0f, 0.0f}, 3.0f, 0);
    CHECK(beside > 0);
    CHECK(grass->instances().size() == placed + beside);

    // A brush of a type the layer lacks, or of no size, places nothing.
    CHECK(grass->paint(hill, centre, 5.0f, 7) == 0);
    CHECK(grass->paint(hill, centre, 0.0f, 0) == 0);

    // Painted plants stay where the brush put them when the terrain changes.
    terrain->set_heightmap(slope(true));
    grass->extract(hill);
    CHECK(grass->instances().size() == placed + beside);

    // An eraser removes the plants within its disc, of one type or any.
    CHECK(grass->erase(core::math::vec2{-8.0f, 0.0f}, 3.0f, 1) == 0);
    CHECK(grass->erase(core::math::vec2{-8.0f, 0.0f}, 3.0f, 0) == beside);
    CHECK(grass->instances() == first);

    // Saving writes the plants to their file, which reads as they are.
    std::string error;
    REQUIRE_MESSAGE(grass->save(nullptr, &error), error);
    runtime::foliage_component reread;
    REQUIRE(reread.set_instances("foliage/painted.foliage", nullptr));
    CHECK(reread.instances() == first);

    // Plants with no file to be saved by are not saved.
    grass->set_instances(std::vector<assets::foliage_instance>{});
    CHECK_FALSE(grass->save(nullptr, &error));
    CHECK(error.find("no file") != std::string::npos);

    // Without a terrain or a physics world, a brush paints on level ground.
    runtime::node& field = scene.create_node(core::string_id{"field"});
    runtime::foliage_component flat;
    flat.set_layer(meadow());
    runtime::foliage_component* lawn = field.add_component(std::move(flat));
    REQUIRE(lawn != nullptr);
    REQUIRE(lawn->paint(field, core::math::vec2{0.0f, 0.0f}, 4.0f, 0) > 0);
    for (const assets::foliage_instance& plant : lawn->instances())
    {
        CHECK(plant.position.z == doctest::Approx(0.0f));
    }
    scenes.quit();
}
