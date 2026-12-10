// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <optional>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include <core/math/math.hpp>
#include <core/time.hpp>
#include <rendering_engine/render_world.hpp>
#include <rendering_engine/volumes/fluid.hpp>
#include <runtime/components/fluid_component.hpp>
#include <runtime/engine_services.hpp>
#include <runtime/node.hpp>
#include <runtime/render_extraction.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_manager.hpp>
#include <runtime/scene_serializer.hpp>

namespace
{
    constexpr const char* k_fluid_scene = R"({
    "format": "alphaengine.scene",
    "version": 3,
    "nodes": [
        {
            "id": 1,
            "name": "fire",
            "parent": null,
            "active": true,
            "transform": {"position": [2, 0, 0], "rotation": [1, 0, 0, 0], "scale": [1, 1, 1]},
            "components": [
                {"type": "fluid", "fields": {"resolution_x": 16, "resolution_y": 24, "resolution_z": 48,
                                             "cell_size": 0.1, "buoyancy": 0.05, "weight": 0.25,
                                             "ambient_temperature": 290, "cooling": 0.5,
                                             "density_dissipation": 0.3, "velocity_dissipation": 0.1,
                                             "vorticity": 4, "pressure_iterations": 40, "time_step": 0.02,
                                             "density_scale": 6, "albedo": [0.5, 0.4, 0.3],
                                             "emission_strength": 2,
                                             "source1_shape": "box", "source1_center": [0, 0, 0.3],
                                             "source1_size": [0.4, 0.4, 0.2], "source1_density_rate": 3,
                                             "source1_temperature_rate": 900, "source1_velocity": [0, 0, 1],
                                             "obstacle2_shape": "sphere", "obstacle2_center": [0, 0, 2],
                                             "obstacle2_size": [0.5, 0.5, 0.5],
                                             "playing": false, "enabled": true}}
            ]
        }
    ]
})";
} // namespace

TEST_CASE("fluid component: its proxy runs the steps the game's time adds up to while it plays")
{
    core::time clock;
    clock.set_fixed_frame_time(1.0 / 30.0);
    // The clock's first tick starts it.
    clock.perform_tick();
    runtime::engine_services services;
    services.time = &clock;
    rendering_engine::render_world world;
    runtime::scene_manager scenes{world, &services};
    scenes.init();
    runtime::scene& scene = scenes.persistent_scene();

    runtime::node& owner = scene.create_node(core::string_id{"smoke"});
    owner.transform.set_position(core::math::vec3{1.0f, 2.0f, 0.0f});
    scene.propagate_transforms();
    runtime::fluid_component* fluid = owner.add_component(runtime::fluid_component{});
    REQUIRE(fluid != nullptr);
    const rendering_engine::fluid_proxy* proxy = world.fluid(fluid->proxy());
    REQUIRE(proxy != nullptr);
    CHECK(proxy->id != 0);
    CHECK(proxy->world.data()[12] == doctest::Approx(1.0f));

    // A frame of 1/30 s is two steps of 1/60 s.
    clock.perform_tick();
    scenes.update();
    runtime::extract_render_proxies(scenes);
    proxy = world.fluid(fluid->proxy());
    REQUIRE(proxy != nullptr);
    CHECK(proxy->steps == 2);
    CHECK(fluid->steps_run() == 2);

    // Paused, it runs none and stays drawn.
    fluid->pause();
    clock.perform_tick();
    scenes.update();
    runtime::extract_render_proxies(scenes);
    CHECK(world.fluid(fluid->proxy())->steps == 0);
    std::vector<const rendering_engine::fluid_proxy*> drawn;
    world.collect_drawn_fluids(drawn);
    CHECK(drawn.size() == 1);

    // A reset is handed on and starts the count again.
    const std::uint64_t serial = world.fluid(fluid->proxy())->reset_serial;
    fluid->reset();
    fluid->play();
    clock.perform_tick();
    scenes.update();
    runtime::extract_render_proxies(scenes);
    CHECK(world.fluid(fluid->proxy())->reset_serial != serial);
    CHECK(fluid->steps_run() == 2);

    owner.set_active(false);
    world.collect_drawn_fluids(drawn);
    CHECK(drawn.empty());
    owner.set_active(true);
    world.collect_drawn_fluids(drawn);
    CHECK(drawn.size() == 1);

    scene.destroy_node(owner);
    scene.apply_deferred();
    world.collect_drawn_fluids(drawn);
    CHECK(drawn.empty());
    scenes.quit();
}

TEST_CASE("fluid component: a scene file saves and loads its settings, sources and obstacles")
{
    const std::optional<runtime::scene_document> document = runtime::scene_document::parse(k_fluid_scene);
    REQUIRE(document.has_value());

    rendering_engine::render_world world;
    runtime::scene_manager scenes{world};
    scenes.init();
    runtime::scene& scene = scenes.persistent_scene();
    runtime::instantiate(*document, scene.root);

    runtime::node* fire = scene.find(core::string_id{"fire"});
    REQUIRE(fire != nullptr);
    const runtime::fluid_component* fluid = fire->get_component<runtime::fluid_component>();
    REQUIRE(fluid != nullptr);
    const rendering_engine::fluid_settings& settings = fluid->settings();
    CHECK(settings.resolution == std::array<std::uint32_t, 3>{16, 24, 48});
    CHECK(settings.cell_size == doctest::Approx(0.1f));
    CHECK(settings.pressure_iterations == 40);
    CHECK(settings.sources[1].shape == rendering_engine::fluid_shape::box);
    CHECK(settings.sources[1].temperature_rate == doctest::Approx(900.0f));
    CHECK(settings.sources[1].velocity.z == doctest::Approx(1.0f));
    CHECK(settings.sources[0].shape == rendering_engine::fluid_shape::none);
    CHECK(settings.obstacles[2].shape == rendering_engine::fluid_shape::sphere);
    CHECK(fluid->look().density_scale == doctest::Approx(6.0f));
    CHECK(fluid->look().albedo.z == doctest::Approx(0.3f));
    CHECK_FALSE(fluid->playing());

    const nlohmann::json saved = nlohmann::json::parse(runtime::save_scene(scene).to_string());
    const nlohmann::json written = nlohmann::json::parse(k_fluid_scene);
    const nlohmann::json& fields = saved["nodes"][0]["components"][0]["fields"];
    CHECK(saved["nodes"][0]["components"][0]["type"] == "fluid");
    for (const auto& [key, value] : written["nodes"][0]["components"][0]["fields"].items())
    {
        INFO(key);
        REQUIRE(fields.contains(key));
        if (value.is_number())
        {
            CHECK(fields[key].get<double>() == doctest::Approx(value.get<double>()));
        }
        else if (value.is_array())
        {
            for (std::size_t i = 0; i < value.size(); ++i)
            {
                CHECK(fields[key][i].get<double>() == doctest::Approx(value[i].get<double>()));
            }
        }
        else
        {
            CHECK(fields[key] == value);
        }
    }
    scenes.quit();
}
