// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <optional>
#include <string_view>

#include <nlohmann/json.hpp>

#include <core/math/math.hpp>
#include <core/time.hpp>
#include <rendering_engine/render_world.hpp>
#include <rendering_engine/water/water_waves.hpp>
#include <runtime/components/water_component.hpp>
#include <runtime/engine_services.hpp>
#include <runtime/node.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_manager.hpp>
#include <runtime/scene_serializer.hpp>

namespace
{
    namespace math = core::math;

    constexpr std::string_view k_water_scene = R"({
    "format": "alphaengine.scene",
    "version": 3,
    "nodes": [
        {
            "id": 1,
            "name": "sea",
            "parent": null,
            "active": true,
            "transform": {"position": [0, 0, -1], "rotation": [1, 0, 0, 0], "scale": [1, 1, 1]},
            "components": [
                {"type": "water", "fields": {"body": "ocean", "size": [3000, 3000], "cell_size": 2,
                                             "wave0_direction": 30, "wave0_wavelength": 24,
                                             "wave0_amplitude": 0.8, "wave0_steepness": 0.6,
                                             "wave2_amplitude": 0.1,
                                             "color": [0.01, 0.05, 0.08, 0.7], "roughness": 0.1,
                                             "ripple_strength": 0.05, "ripple_wavelength": 2,
                                             "absorption": [0.6, 0.2, 0.1], "refraction": 0.03,
                                             "foam_width": 1.2, "foam_strength": 0.5, "density": 1025}}
            ]
        }
    ]
})";
} // namespace

TEST_CASE("water component: a lake's queries read the waves over its rectangle, at its node's height")
{
    rendering_engine::render_world world;
    runtime::scene_manager scenes{world};
    scenes.init();
    runtime::scene& scene = scenes.persistent_scene();

    runtime::node& owner = scene.create_node(core::string_id{"lake"});
    owner.transform.set_position(math::vec3{100.0f, 0.0f, 5.0f});
    scene.propagate_transforms();
    runtime::water_component water;
    water.size = math::vec2{20.0f, 10.0f};
    water.waves[0] = {0.0f, 8.0f, 0.25f, 0.5f};
    runtime::water_component* attached = owner.add_component(std::move(water));
    REQUIRE(attached != nullptr);

    const float time = 3.5f;
    const std::optional<rendering_engine::water_surface_sample> inside =
        attached->surface_at(owner, 104.0f, 2.0f, time);
    REQUIRE(inside.has_value());
    const rendering_engine::water_surface_sample expected =
        rendering_engine::water_surface_at(attached->waves, math::vec2{104.0f, 2.0f}, time);
    CHECK(inside->height == doctest::Approx(5.0f + expected.height));
    CHECK(inside->normal.x == doctest::Approx(expected.normal.x));
    CHECK_FALSE(attached->surface_at(owner, 111.0f, 0.0f, time).has_value());
    CHECK_FALSE(attached->surface_at(owner, 100.0f, 5.5f, time).has_value());
    CHECK(attached->covers(owner, 90.5f, -4.5f));

    // With no engine, the clock reads 0.
    REQUIRE(attached->height_at(owner, 100.0f, 0.0f).has_value());
    CHECK(*attached->height_at(owner, 100.0f, 0.0f) ==
          doctest::Approx(5.0f +
                          rendering_engine::water_surface_at(attached->waves, math::vec2{100.0f, 0.0f}, 0.0f).height));

    // Turned a quarter about Z, the rectangle's long side runs along the world's Y.
    owner.transform.set_quaternion(math::quat_from_basis(
        math::vec3{0.0f, 1.0f, 0.0f}, math::vec3{-1.0f, 0.0f, 0.0f}, math::vec3{0.0f, 0.0f, 1.0f}));
    scene.propagate_transforms();
    CHECK(attached->covers(owner, 100.0f, 9.0f));
    CHECK_FALSE(attached->covers(owner, 109.0f, 0.0f));

    // An ocean lies under every point.
    attached->body = rendering_engine::water_body::ocean;
    CHECK(attached->covers(owner, -5000.0f, 9000.0f));
    CHECK(attached->height_at(owner, -5000.0f, 9000.0f).has_value());

    const runtime::water_component copy = attached->clone();
    CHECK(copy.body == rendering_engine::water_body::ocean);
    CHECK(copy.waves[0] == attached->waves[0]);
    CHECK_FALSE(copy.renderer().drawn());
    scenes.quit();
}

TEST_CASE("water component: the queries keep the time of the fixed steps, not the real time")
{
    core::time clock{0.25, 2};
    runtime::engine_services services;
    services.time = &clock;
    rendering_engine::render_world world;
    runtime::scene_manager scenes{world, &services};
    scenes.init();
    runtime::node& owner = scenes.persistent_scene().create_node(core::string_id{"ocean"});
    runtime::water_component water;
    water.body = rendering_engine::water_body::ocean;
    water.waves[0] = {0.0f, 8.0f, 0.25f, 0.5f};
    runtime::water_component* attached = owner.add_component(std::move(water));
    REQUIRE(attached != nullptr);

    // A long frame runs two steps and drops the rest.
    clock.accumulate(3.0);
    while (clock.next_fixed_step())
    {
    }
    CHECK(runtime::water_component::clock_of(owner) == 0.5);
    REQUIRE(attached->height_at(owner, 1.0f, 0.0f).has_value());
    CHECK(*attached->height_at(owner, 1.0f, 0.0f) ==
          doctest::Approx(rendering_engine::water_surface_at(attached->waves, math::vec2{1.0f, 0.0f}, 0.5f).height));
    scenes.quit();
}

TEST_CASE("water component: a scene file reads and saves its settings and waves")
{
    const std::optional<runtime::scene_document> document = runtime::scene_document::parse(k_water_scene);
    REQUIRE(document.has_value());

    rendering_engine::render_world world;
    runtime::scene_manager scenes{world};
    scenes.init();
    runtime::scene& scene = scenes.persistent_scene();
    runtime::instantiate(*document, scene.root);

    runtime::node* sea = scene.find(core::string_id{"sea"});
    REQUIRE(sea != nullptr);
    const runtime::water_component* water = sea->get_component<runtime::water_component>();
    REQUIRE(water != nullptr);
    CHECK(water->body == rendering_engine::water_body::ocean);
    CHECK(water->size.x == doctest::Approx(3000.0f));
    CHECK(water->cell_size == doctest::Approx(2.0f));
    CHECK(water->waves[0].direction == doctest::Approx(30.0f));
    CHECK(water->waves[0].wavelength == doctest::Approx(24.0f));
    CHECK(water->waves[0].amplitude == doctest::Approx(0.8f));
    CHECK(water->waves[0].steepness == doctest::Approx(0.6f));
    CHECK(water->waves[1].amplitude == doctest::Approx(0.0f));
    CHECK(water->waves[2].amplitude == doctest::Approx(0.1f));
    CHECK(water->look.body.w == doctest::Approx(0.7f));
    CHECK(water->look.roughness == doctest::Approx(0.1f));
    CHECK(water->look.ripple_wavelength == doctest::Approx(2.0f));
    CHECK(water->look.absorption.y == doctest::Approx(0.2f));
    CHECK(water->look.refraction == doctest::Approx(0.03f));
    CHECK(water->look.foam_width == doctest::Approx(1.2f));
    CHECK(water->look.foam_strength == doctest::Approx(0.5f));
    CHECK(water->density == doctest::Approx(1025.0f));

    const nlohmann::json saved = nlohmann::json::parse(runtime::save_scene(scene).to_string());
    const nlohmann::json& component = saved["nodes"][0]["components"][0];
    CHECK(component["type"] == "water");
    const nlohmann::json& fields = component["fields"];
    CHECK(fields["body"] == "ocean");
    CHECK(fields["wave0_wavelength"].get<double>() == doctest::Approx(24.0));
    CHECK(fields["wave3_steepness"].get<double>() == doctest::Approx(0.5));
    CHECK(fields["color"][1].get<double>() == doctest::Approx(0.05));
    CHECK(fields["ripple_strength"].get<double>() == doctest::Approx(0.05));
    CHECK(fields["absorption"][0].get<double>() == doctest::Approx(0.6));
    CHECK(fields["foam_width"].get<double>() == doctest::Approx(1.2));
    CHECK(fields["density"].get<double>() == doctest::Approx(1025.0));
    scenes.quit();
}
