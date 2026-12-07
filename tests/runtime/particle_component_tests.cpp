// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <memory>
#include <optional>
#include <string>

#include <nlohmann/json.hpp>

#include <core/math/math.hpp>
#include <rendering_engine/particles/particle_proxy.hpp>
#include <rendering_engine/render_world.hpp>
#include <runtime/components/particle_component.hpp>
#include <runtime/node.hpp>
#include <runtime/render_extraction.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_manager.hpp>
#include <runtime/scene_serializer.hpp>
#include <tests/support/test_support.hpp>

namespace
{
    // An effect of one looping emitter of 100 particles a second that live
    // half a second, its rate scaled by "intensity", tinted by "tint".
    constexpr const char* k_effect = R"({
    "parameters": { "intensity": 1.0, "tint": [1, 1, 1, 1] },
    "emitters": [
        { "max_particles": 1000, "duration": 1.0, "rate": 100, "lifetime": 0.5,
          "bindings": { "rate": "intensity", "color": "tint" } }
    ]
})";

    const rendering_engine::particle_proxy& proxy_of(const rendering_engine::render_world& world,
                                                     const runtime::particle_component& particles)
    {
        const rendering_engine::particle_proxy* proxy = world.particle_effect(particles.proxy());
        REQUIRE(proxy != nullptr);
        return *proxy;
    }
} // namespace

TEST_CASE("particle component: it plays its effect on game time, and its proxy follows the node")
{
    const tests::temporary_directory directory;
    const std::string path = directory.write_file("fire.particles.json", k_effect).generic_string();

    rendering_engine::render_world world;
    runtime::scene_manager scenes{world};
    scenes.init();
    runtime::scene& scene = scenes.persistent_scene();
    runtime::node& owner = scene.create_node(core::string_id{"fire"});
    owner.transform.set_position(core::math::vec3{3.0f, 0.0f, 0.0f});
    scene.propagate_transforms();

    runtime::particle_component component;
    REQUIRE(component.set_effect(path, nullptr));
    CHECK(component.effect_path() == path);
    // The same file is one effect, however many play it.
    CHECK(runtime::load_particle_effect(path) == component.effect());
    runtime::particle_component* particles = owner.add_component(std::move(component));
    REQUIRE(particles != nullptr);
    REQUIRE(world.particle_effects().size() == 1);
    // It plays as it attaches.
    CHECK(particles->is_playing());

    // Half a second of game time spawns half a second's particles, handed to the proxy with the time.
    particles->advance(0.5);
    runtime::extract_render_proxies(scenes);
    const rendering_engine::particle_proxy* proxy = &proxy_of(world, *particles);
    CHECK(proxy->effect == particles->effect());
    REQUIRE(proxy->emitters.size() == 1);
    CHECK(proxy->emitters[0].spawn_count == 50);
    CHECK(proxy->delta_seconds == doctest::Approx(0.5f));
    CHECK(proxy->world.data()[12] == doctest::Approx(3.0f));
    CHECK(proxy->previous_world.data()[12] == doctest::Approx(3.0f));
    CHECK(proxy->active);

    // A frame with no game time (a paused game) spawns nothing and freezes the particles.
    owner.transform.set_position(core::math::vec3{5.0f, 0.0f, 0.0f});
    scene.propagate_transforms();
    runtime::extract_render_proxies(scenes);
    proxy = &proxy_of(world, *particles);
    CHECK(proxy->emitters[0].spawn_count == 0);
    CHECK(proxy->delta_seconds == doctest::Approx(0.0f));
    CHECK(proxy->world.data()[12] == doctest::Approx(5.0f));
    CHECK(proxy->previous_world.data()[12] == doctest::Approx(3.0f));

    // The parameters drive what their bindings name, each of its own kind.
    CHECK(particles->set_parameter("intensity", 2.0f));
    CHECK_FALSE(particles->set_parameter("intensity", core::math::vec4{1.0f}));
    CHECK_FALSE(particles->set_parameter("missing", 1.0f));
    CHECK(particles->set_parameter("tint", core::math::vec4{1.0f, 0.5f, 0.25f, 1.0f}));
    CHECK(particles->parameter("intensity")->x == doctest::Approx(2.0f));
    CHECK_FALSE(particles->parameter("missing").has_value());
    particles->advance(0.5);
    runtime::extract_render_proxies(scenes);
    proxy = &proxy_of(world, *particles);
    CHECK(proxy->emitters[0].spawn_count == 100);
    CHECK(proxy->emitters[0].controls.rate == doctest::Approx(2.0f));
    CHECK(proxy->emitters[0].controls.color.y == doctest::Approx(0.5f));
    particles->reset_parameters();
    CHECK(particles->parameter("intensity")->x == doctest::Approx(1.0f));

    // A stop lets the live particles die out; a clear kills them.
    particles->stop();
    CHECK_FALSE(particles->is_playing());
    CHECK(particles->is_alive());
    particles->advance(1.0);
    CHECK_FALSE(particles->is_alive());
    const uint32_t revision = proxy_of(world, *particles).clear_revision;
    particles->clear();
    runtime::extract_render_proxies(scenes);
    CHECK(proxy_of(world, *particles).clear_revision == revision + 1);

    // An inactive node hides and freezes its particles; a budget reaches the proxy.
    particles->set_max_particles(300);
    particles->set_seed(9);
    owner.set_active(false);
    CHECK_FALSE(proxy_of(world, *particles).active);
    owner.set_active(true);
    runtime::extract_render_proxies(scenes);
    CHECK(proxy_of(world, *particles).active);
    CHECK(proxy_of(world, *particles).max_particles == 300);
    CHECK(proxy_of(world, *particles).seed == 9);

    // An effect that does not load leaves the one playing.
    {
        const tests::scoped_log_level quiet{core::logging::verbosity::error};
        CHECK_FALSE(particles->set_effect("no/such/effect.particles.json", nullptr));
    }
    CHECK(particles->effect() != nullptr);

    scene.destroy_node(owner);
    scene.apply_deferred();
    CHECK(world.particle_effects().empty());
    scenes.quit();
}

TEST_CASE("particle component: one that does not auto play waits for play, and a scene file saves its fields")
{
    const tests::temporary_directory directory;
    const std::string path = directory.write_file("fire.particles.json", k_effect).generic_string();
    nlohmann::json document = nlohmann::json::parse(R"({
    "format": "alphaengine.scene",
    "version": 3,
    "nodes": [
        {
            "id": 1,
            "name": "fire",
            "parent": null,
            "active": true,
            "transform": {"position": [0, 0, 0], "rotation": [1, 0, 0, 0], "scale": [1, 1, 1]},
            "components": [
                {"type": "particles", "fields": {"auto_play": false, "max_particles": 500, "seed": 4}}
            ]
        }
    ]
})");
    document["nodes"][0]["components"][0]["fields"]["effect"] = path;
    const std::optional<runtime::scene_document> parsed = runtime::scene_document::parse(document.dump());
    REQUIRE(parsed.has_value());

    rendering_engine::render_world world;
    runtime::scene_manager scenes{world};
    scenes.init();
    runtime::scene& scene = scenes.persistent_scene();
    runtime::instantiate(*parsed, scene.root);

    runtime::node* fire = scene.find(core::string_id{"fire"});
    REQUIRE(fire != nullptr);
    runtime::particle_component* particles = fire->get_component<runtime::particle_component>();
    REQUIRE(particles != nullptr);
    CHECK(particles->effect() != nullptr);
    CHECK_FALSE(particles->auto_play());
    CHECK(particles->max_particles() == 500);
    CHECK(particles->seed() == 4);
    CHECK_FALSE(particles->is_playing());
    particles->advance(0.5);
    runtime::extract_render_proxies(scenes);
    CHECK(proxy_of(world, *particles).emitters[0].spawn_count == 0);
    particles->play();
    particles->advance(0.5);
    runtime::extract_render_proxies(scenes);
    CHECK(proxy_of(world, *particles).emitters[0].spawn_count == 50);

    const nlohmann::json saved = nlohmann::json::parse(runtime::save_scene(scene).to_string());
    const nlohmann::json& component = saved["nodes"][0]["components"][0];
    CHECK(component["type"] == "particles");
    CHECK(component["fields"]["auto_play"] == false);
    CHECK(component["fields"]["max_particles"] == 500);
    CHECK(component["fields"]["seed"] == 4);
    CHECK(component["fields"]["effect"].get<std::string>().ends_with("fire.particles.json"));
    scenes.quit();
}
