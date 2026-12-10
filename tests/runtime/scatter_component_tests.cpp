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

#include <assets/scatter.hpp>
#include <assets/terrain.hpp>
#include <assets/terrain_edit.hpp>
#include <core/math/math.hpp>
#include <rendering_engine/render_world.hpp>
#include <runtime/components/scatter_component.hpp>
#include <runtime/components/terrain_component.hpp>
#include <runtime/node.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_manager.hpp>
#include <runtime/scene_serializer.hpp>
#include <tests/support/material_fixture.hpp>

namespace
{
    // A flat 64 m terrain, 33 samples across, every sample at half its 8 m height.
    assets::heightmap flat()
    {
        assets::heightmap heights;
        heights.resolution = 33;
        heights.samples.assign(33u * 33u, 32768);
        return heights;
    }

    // A rule of one copy at the centre of each 8 m cell, below 5 m.
    assets::scatter_rule rocks()
    {
        assets::scatter_rule rule;
        rule.spacing = 8.0f;
        rule.jitter = 0.0f;
        rule.random_yaw = false;
        rule.max_height = 5.0f;
        return rule;
    }

    struct fixture
    {
        rendering_engine::render_world world;
        runtime::scene_manager scenes{world};
        runtime::scene* scene{nullptr};
        runtime::node* ground{nullptr};
        runtime::terrain_component* terrain{nullptr};

        fixture()
        {
            scenes.init();
            scene = &scenes.persistent_scene();
            ground = &scene->create_node(core::string_id{"ground"});
            ground->transform.set_position(core::math::vec3{0.0f, 0.0f, 10.0f});
            runtime::terrain_component made;
            made.size = 64.0f;
            made.height_scale = 8.0f;
            made.set_heightmap(flat());
            terrain = ground->add_component(std::move(made));
            scene->propagate_transforms();
        }

        ~fixture()
        {
            scenes.quit();
        }

        fixture(const fixture&) = delete;
        fixture& operator=(const fixture&) = delete;

        runtime::scatter_component& add_scatter(const char* name, const assets::scatter_rule& rule)
        {
            runtime::node& child = scene->create_node(core::string_id{name}, ground);
            scene->propagate_transforms();
            runtime::scatter_component made;
            made.rule = rule;
            return *child.add_component(std::move(made));
        }
    };

    constexpr std::string_view k_scatter_scene = R"({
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
                {"type": "terrain", "fields": {"heightmap": "terrain/flat.r16", "size": 64, "height_scale": 8}}
            ]
        },
        {
            "id": 2,
            "name": "trees",
            "parent": 1,
            "active": true,
            "transform": {"position": [0, 0, 0], "rotation": [1, 0, 0, 0], "scale": [1, 1, 1]},
            "components": [
                {"type": "scatter", "fields": {"spacing": 16, "jitter": 0, "density": 1, "max_slope": 30,
                                               "layer_weights": [1, 0.5, 1, 1], "seed": 42, "max_instances": 500,
                                               "random_yaw": false}}
            ]
        }
    ]
})";
} // namespace

TEST_CASE("scatter component: places its rule's copies over the terrain above it, where its node places it")
{
    fixture f;
    runtime::scatter_component& scatter = f.add_scatter("rocks", rocks());
    runtime::node* owner = f.scene->find(core::string_id{"rocks"});
    REQUIRE(owner != nullptr);

    scatter.extract(*owner);
    CHECK(scatter.cells_evaluated() == 64);
    REQUIRE(scatter.instance_count() == 64);
    // The first cell's centre, on the surface 4 m above the terrain's node, 10 m up.
    const core::math::vec4 first = scatter.instance_transforms()[0] * core::math::vec4{0.0f, 0.0f, 0.0f, 1.0f};
    CHECK(first.x == doctest::Approx(-28.0f));
    CHECK(first.y == doctest::Approx(28.0f));
    CHECK(first.z == doctest::Approx(14.0f).epsilon(0.001));

    // Nothing changed: nothing is evaluated again.
    scatter.extract(*owner);
    CHECK(scatter.cells_evaluated() == 0);

    // Moving the terrain moves the copies, without evaluating the rule.
    f.ground->transform.set_position(core::math::vec3{100.0f, 0.0f, 10.0f});
    f.scene->propagate_transforms();
    scatter.extract(*owner);
    CHECK(scatter.cells_evaluated() == 0);
    const core::math::vec4 moved = scatter.instance_transforms()[0] * core::math::vec4{0.0f, 0.0f, 0.0f, 1.0f};
    CHECK(moved.x == doctest::Approx(72.0f));

    // A change to the rule places every copy again.
    scatter.rule.spacing = 16.0f;
    scatter.extract(*owner);
    CHECK(scatter.cells_evaluated() == 16);
    CHECK(scatter.instance_count() == 16);

    // At most max_instances are drawn.
    scatter.max_instances = 5;
    scatter.invalidate();
    scatter.extract(*owner);
    CHECK(scatter.instance_count() == 5);
    CHECK(scatter.placements().size() == 5);

    // A node with no terrain above it places nothing.
    runtime::node& alone = f.scene->create_node(core::string_id{"alone"});
    runtime::scatter_component* lonely = alone.add_component(runtime::scatter_component{});
    REQUIRE(lonely != nullptr);
    lonely->extract(alone);
    CHECK(lonely->instance_count() == 0);
}

TEST_CASE("scatter component: a brush stroke places again only the copies in the cells it reached")
{
    fixture f;
    // 2 m cells: a 32 x 32 grid, kept in four chunks of 16 x 16.
    assets::scatter_rule fine = rocks();
    fine.spacing = 2.0f;
    runtime::scatter_component& scatter = f.add_scatter("rocks", fine);
    runtime::node* owner = f.scene->find(core::string_id{"rocks"});
    REQUIRE(owner != nullptr);
    scatter.extract(*owner);
    REQUIRE(scatter.cells_evaluated() == 1024);
    REQUIRE(scatter.instance_count() == 1024);

    // Raising a 4 m patch in the -X, +Y quarter above the rule's 5 m.
    assets::terrain_brush raise_brush{};
    raise_brush.mode = assets::terrain_brush_mode::raise;
    raise_brush.radius = 4.0f;
    raise_brush.falloff = 0.0f;
    raise_brush.strength = 3.0f;
    const assets::terrain_edit edit =
        f.terrain->apply_brush(*f.ground, core::math::vec3{-20.0f, 20.0f, 0.0f}, raise_brush);
    REQUIRE(edit.changed());

    scatter.extract(*owner);
    CHECK(scatter.cells_evaluated() == 256);
    CHECK(scatter.instance_count() < 1024);
    CHECK(scatter.instance_count() > 1000);

    // What it places is what evaluating the whole rule over the edited terrain places.
    runtime::scatter_component& fresh = f.add_scatter("fresh", fine);
    runtime::node* fresh_owner = f.scene->find(core::string_id{"fresh"});
    REQUIRE(fresh_owner != nullptr);
    fresh.extract(*fresh_owner);
    CHECK(fresh.cells_evaluated() == 1024);
    CHECK(fresh.placements() == scatter.placements());

    // Setting a new heightmap places every copy again.
    f.terrain->set_heightmap(flat());
    scatter.extract(*owner);
    CHECK(scatter.cells_evaluated() == 1024);
    CHECK(scatter.instance_count() == 1024);
}

TEST_CASE("scatter component: baked placements are drawn as they were written, whatever the terrain does")
{
    tests::mounted_content content;
    fixture f;
    runtime::scatter_component& scatter = f.add_scatter("rocks", rocks());
    runtime::node* owner = f.scene->find(core::string_id{"rocks"});
    REQUIRE(owner != nullptr);
    scatter.extract(*owner);
    REQUIRE(scatter.instance_count() == 64);

    std::string error;
    REQUIRE(scatter.bake("rocks.scatter", &error));
    CHECK(scatter.baked());
    CHECK(scatter.baked_reference() == "rocks.scatter");
    const std::vector<assets::scatter_placement> baked = scatter.placements();

    // A stroke that would remove a copy leaves the baked ones as they are.
    assets::terrain_brush raise_brush{};
    raise_brush.mode = assets::terrain_brush_mode::raise;
    raise_brush.radius = 4.0f;
    raise_brush.falloff = 0.0f;
    raise_brush.strength = 3.0f;
    f.terrain->apply_brush(*f.ground, core::math::vec3{-28.0f, 28.0f, 0.0f}, raise_brush);
    scatter.extract(*owner);
    CHECK(scatter.cells_evaluated() == 0);
    CHECK(scatter.instance_count() == 64);
    CHECK(scatter.placements() == baked);

    // Another component reads the file back.
    runtime::scatter_component& reader = f.add_scatter("reader", rocks());
    REQUIRE(reader.set_baked("rocks.scatter", nullptr));
    CHECK(reader.placements() == baked);
    CHECK_FALSE(reader.set_baked("missing.scatter", nullptr));
    CHECK(reader.baked());

    // Clearing the bake evaluates the rule over the edited terrain again.
    REQUIRE(scatter.set_baked("", nullptr));
    scatter.extract(*owner);
    CHECK(scatter.cells_evaluated() == 64);
    CHECK(scatter.instance_count() == 63);
}

TEST_CASE("scatter component: a scene file reads its rule and saves it")
{
    tests::mounted_content content;
    const std::vector<std::byte> bytes = assets::encode_heightmap(flat(), "flat.r16");
    content.write("terrain/flat.r16", std::string{reinterpret_cast<const char*>(bytes.data()), bytes.size()});
    const std::optional<runtime::scene_document> document = runtime::scene_document::parse(k_scatter_scene);
    REQUIRE(document.has_value());

    rendering_engine::render_world world;
    runtime::scene_manager scenes{world};
    scenes.init();
    runtime::scene& scene = scenes.persistent_scene();
    runtime::instantiate(*document, scene.root);
    scene.propagate_transforms();

    runtime::node* trees = scene.find(core::string_id{"trees"});
    REQUIRE(trees != nullptr);
    runtime::scatter_component* scatter = trees->get_component<runtime::scatter_component>();
    REQUIRE(scatter != nullptr);
    CHECK(scatter->rule.spacing == doctest::Approx(16.0f));
    CHECK(scatter->rule.max_slope == doctest::Approx(30.0f));
    CHECK(scatter->rule.layer_weights.y == doctest::Approx(0.5f));
    CHECK(scatter->rule.seed == 42);
    CHECK(scatter->max_instances == 500);
    CHECK_FALSE(scatter->rule.random_yaw);
    scatter->extract(*trees);
    CHECK(scatter->instance_count() > 0);
    CHECK(scatter->instance_count() <= 16);

    const nlohmann::json saved = nlohmann::json::parse(runtime::save_scene(scene).to_string());
    const nlohmann::json* fields = nullptr;
    for (const nlohmann::json& node : saved["nodes"])
    {
        for (const nlohmann::json& component : node["components"])
        {
            if (component["type"] == "scatter")
            {
                fields = &component["fields"];
            }
        }
    }
    REQUIRE(fields != nullptr);
    CHECK((*fields)["spacing"].get<double>() == doctest::Approx(16.0));
    CHECK((*fields)["seed"] == 42);
    CHECK((*fields)["layer_weights"][0].get<double>() == doctest::Approx(1.0));
    CHECK((*fields)["baked"] == "");
    CHECK((*fields)["mask"] == "");
    scenes.quit();
}
