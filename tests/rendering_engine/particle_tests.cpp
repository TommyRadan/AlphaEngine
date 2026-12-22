// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <memory>
#include <vector>

#include <assets/particle_effect.hpp>
#include <rendering_engine/particles/particle_proxy.hpp>
#include <rendering_engine/particles/particle_spawner.hpp>
#include <rendering_engine/render_world.hpp>

namespace
{
    assets::particle_emitter steady(float rate)
    {
        assets::particle_emitter emitter{};
        emitter.rate = rate;
        emitter.duration = 1.0f;
        emitter.max_particles = 100000;
        emitter.lifetime = {0.5f, 2.0f};
        return emitter;
    }

    // Advances @p spawner in @p steps steps of @p dt and returns what it spawned.
    uint32_t run(rendering_engine::particle_spawner& spawner,
                 const assets::particle_emitter& emitter,
                 double dt,
                 int steps,
                 const rendering_engine::particle_emitter_controls& controls = {})
    {
        uint32_t total = 0;
        for (int i = 0; i < steps; ++i)
        {
            total += spawner.advance(emitter, dt, controls);
        }
        return total;
    }
} // namespace

TEST_CASE("particles: an emitter spawns nothing until it plays, then its rate a second, whatever the step")
{
    const assets::particle_emitter emitter = steady(100.0f);
    rendering_engine::particle_spawner spawner;
    CHECK(run(spawner, emitter, 0.1, 10) == 0);
    CHECK_FALSE(spawner.alive(emitter));

    spawner.play();
    CHECK(spawner.emitting(emitter));
    CHECK(run(spawner, emitter, 1.0 / 60.0, 60) == 100);

    // A rate below one a step still spawns on time: the fraction carries over.
    const assets::particle_emitter slow = steady(3.0f);
    rendering_engine::particle_spawner trickle;
    trickle.play();
    CHECK(run(trickle, slow, 1.0 / 60.0, 120) == 6);

    // A paused game passes no time, and spawns nothing.
    CHECK(trickle.advance(slow, 0.0) == 0);
}

TEST_CASE("particles: the start delay holds an emitter back, and one that does not loop stops after its cycle")
{
    assets::particle_emitter emitter = steady(10.0f);
    emitter.start_delay = 0.5f;
    emitter.duration = 2.0f;
    emitter.looping = false;
    rendering_engine::particle_spawner spawner;
    spawner.play();
    CHECK(run(spawner, emitter, 0.25, 2) == 0);
    CHECK(run(spawner, emitter, 0.25, 8) == 20);
    CHECK_FALSE(spawner.emitting(emitter));
    // Its particles live on for up to their longest lifetime, then it is done.
    CHECK(spawner.alive(emitter));
    CHECK(run(spawner, emitter, 0.25, 4) == 0);
    CHECK(spawner.alive(emitter));
    run(spawner, emitter, 0.25, 4);
    CHECK_FALSE(spawner.alive(emitter));

    // Played again, it starts over.
    spawner.play();
    CHECK(spawner.emitting(emitter));
    CHECK(run(spawner, emitter, 0.25, 10) == 20);
}

TEST_CASE("particles: bursts fire at their times in every cycle, their repeats an interval apart")
{
    assets::particle_emitter emitter = steady(0.0f);
    emitter.duration = 1.0f;
    emitter.bursts = {{0.0f, 50, 1, 0.0f}, {0.5f, 10, 3, 0.125f}};
    rendering_engine::particle_spawner spawner;
    spawner.play();
    // The first step starts at the cycle's start, so a burst at 0 fires at once.
    CHECK(spawner.advance(emitter, 0.25) == 50);
    CHECK(spawner.advance(emitter, 0.25) == 0);
    CHECK(spawner.advance(emitter, 0.125) == 10);
    CHECK(spawner.advance(emitter, 0.375) == 20);
    // The next cycle fires them all again; one long step counts every burst it passes.
    CHECK(spawner.advance(emitter, 2.0) == 2 * (50 + 30));

    // A burst repeat past the cycle's end never fires.
    emitter.bursts = {{0.9f, 5, 4, 0.05f}};
    rendering_engine::particle_spawner late;
    late.play();
    CHECK(late.advance(emitter, 0.999) == 10);
}

TEST_CASE("particles: the controls scale the rate and the bursts, and the count stops at the emitter's cap")
{
    assets::particle_emitter emitter = steady(100.0f);
    emitter.bursts = {{0.0f, 10, 1, 0.0f}};
    rendering_engine::particle_emitter_controls controls{};
    controls.rate = 0.5f;
    controls.burst = 3.0f;
    rendering_engine::particle_spawner spawner;
    spawner.play();
    CHECK(run(spawner, emitter, 0.5, 1, controls) == 25 + 30);

    emitter.max_particles = 64;
    controls.rate = 1000.0f;
    CHECK(spawner.advance(emitter, 0.5, controls) == 64);
}

TEST_CASE("particles: a stopped emitter spawns no more, and its particles outlive it by their lifetime scaled")
{
    const assets::particle_emitter emitter = steady(100.0f);
    rendering_engine::particle_emitter_controls controls{};
    controls.lifetime = 2.0f;
    rendering_engine::particle_spawner spawner;
    spawner.play();
    CHECK(run(spawner, emitter, 0.1, 5, controls) == 50);
    spawner.stop();
    CHECK_FALSE(spawner.emitting(emitter));
    CHECK(run(spawner, emitter, 0.5, 7) == 0);
    CHECK(spawner.alive(emitter));
    run(spawner, emitter, 0.5, 1);
    CHECK_FALSE(spawner.alive(emitter));

    // Clearing forgets the live particles at once.
    spawner.play();
    run(spawner, emitter, 0.1, 1);
    spawner.stop();
    spawner.clear();
    CHECK_FALSE(spawner.alive(emitter));
}

TEST_CASE("particles: an effect's parameters drive the properties their bindings name")
{
    const std::optional<assets::particle_effect> effect = assets::parse_particle_effect(R"({
        "parameters": { "intensity": 2.0, "tint": [1, 0.5, 0, 1], "target": [1, 2, 3], "unused": 9 },
        "emitters": [ { "bindings": { "rate": "intensity", "size": "intensity", "wind": "intensity", "color": "tint",
                                      "attractor_position": "target" } }, {} ]
    })");
    REQUIRE(effect.has_value());
    std::vector<core::math::vec4> values;
    rendering_engine::default_particle_parameters(*effect, values);
    REQUIRE(values.size() == 4);

    const rendering_engine::particle_emitter_controls bound =
        rendering_engine::resolve_particle_controls(effect->emitters[0], values);
    CHECK(bound.rate == doctest::Approx(2.0f));
    CHECK(bound.size == doctest::Approx(2.0f));
    CHECK(bound.wind == doctest::Approx(2.0f));
    CHECK(bound.speed == doctest::Approx(1.0f));
    CHECK(bound.color == core::math::vec4{1.0f, 0.5f, 0.0f, 1.0f});
    CHECK(bound.attractor_position_set);
    CHECK(bound.attractor_position.y == doctest::Approx(2.0f));

    // An emitter without bindings keeps every property as authored.
    CHECK(rendering_engine::resolve_particle_controls(effect->emitters[1], values) ==
          rendering_engine::particle_emitter_controls{});

    // A negative number scales to nothing; a binding past the values is ignored.
    values[0].x = -1.0f;
    CHECK(rendering_engine::resolve_particle_controls(effect->emitters[0], values).rate == doctest::Approx(0.0f));
    CHECK(rendering_engine::resolve_particle_controls(effect->emitters[0], {}) ==
          rendering_engine::particle_emitter_controls{});
}

TEST_CASE("particles: the render world keeps its particle effects in creation order, each under an id of its own")
{
    rendering_engine::render_world world;
    rendering_engine::particle_proxy proxy{};
    proxy.effect = std::make_shared<assets::particle_effect>();
    proxy.seed = 7;
    const rendering_engine::particle_proxy_handle first = world.create_particle_effect(proxy);
    const rendering_engine::particle_proxy_handle second = world.create_particle_effect(proxy);
    REQUIRE(world.particle_effects().size() == 2);
    const uint64_t first_id = world.particle_effect(first)->id;
    CHECK(first_id != 0);
    CHECK(world.particle_effect(second)->id != first_id);
    CHECK(world.particle_effect(second)->seed == 7);

    world.destroy_particle_effect(first);
    CHECK(world.particle_effect(first) == nullptr);
    REQUIRE(world.particle_effects().size() == 1);
    CHECK(world.particle_effects()[0].id == world.particle_effect(second)->id);

    // An id is never handed out again, even after its proxy is gone.
    const rendering_engine::particle_proxy_handle third = world.create_particle_effect(proxy);
    CHECK(world.particle_effect(third)->id != first_id);
    world.destroy_particle_effect(first);
    CHECK(world.particle_effects().size() == 2);
}
