// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cstddef>
#include <memory>
#include <string>

#include <assets/particle_effect.hpp>
#include <core/log.hpp>
#include <rendering_engine/gpu/backend/null/null_device.hpp>
#include <rendering_engine/particles/particle_proxy.hpp>
#include <rendering_engine/particles/particle_system.hpp>
#include <rendering_engine/passes/pass.hpp>
#include <rendering_engine/render_world.hpp>
#include <tests/support/material_fixture.hpp>
#include <tests/support/test_support.hpp>

namespace
{
    // A render world holding one effect of a sorted and an unsorted emitter,
    // each spawning a few particles a frame.
    struct particle_world
    {
        particle_world()
        {
            auto effect = std::make_shared<assets::particle_effect>();
            assets::particle_emitter sparks{};
            sparks.max_particles = 2000;
            assets::particle_emitter smoke{};
            smoke.max_particles = 1000;
            smoke.render.sort = true;
            smoke.render.blend = assets::particle_blend::alpha;
            effect->emitters = {sparks, smoke};

            rendering_engine::particle_proxy proxy{};
            proxy.effect = effect;
            proxy.emitters.resize(2);
            proxy.emitters[0].spawn_count = 30;
            proxy.emitters[1].spawn_count = 5;
            proxy.delta_seconds = 1.0f / 60.0f;
            world.create_particle_effect(proxy);
        }

        rendering_engine::render_world world;
    };
} // namespace

TEST_CASE("particles: the particle kernels and draws are made against their layouts, and simulate once a frame")
{
    rendering_engine::gpu::backend::null::null_device device;
    device.set_runs_compute(true);
    device.set_draws_indirect(true);
    const tests::material_layouts layouts{device};
    rendering_engine::particle_system system{device, layouts.scene_frame_layout(), 65536};
    for (const std::string& error : device.pipeline_errors())
    {
        FAIL_CHECK(error);
    }
    REQUIRE(system.supported());
    CHECK(system.stats().budget == 65536);

    // Nothing to simulate before the world has an effect.
    rendering_engine::render_world empty;
    system.update(empty);
    CHECK_FALSE(system.begin_simulation(1));
    CHECK(system.stats().effects == 0);

    particle_world scene;
    system.update(scene.world);
    CHECK(system.stats().effects == 1);
    CHECK(system.stats().simulated == 1);
    CHECK(system.stats().emitters == 2);
    CHECK(system.stats().reserved == 2048 + 1024);
    CHECK(system.frame().blocks.size() == (2048 + 1024) / rendering_engine::particle_block_size);
    CHECK(system.frame().sort_chunks.size() == 1024 / rendering_engine::particle_sort_chunk);

    // The first view to ask simulates the frame; the frame's other views do not.
    CHECK(system.begin_simulation(2));
    CHECK_FALSE(system.begin_simulation(2));
    const std::unique_ptr<rendering_engine::gpu::command_encoder> encoder = device.create_command_encoder();
    REQUIRE(encoder != nullptr);
    system.record_simulation(*encoder);
    CHECK(device.dispatch_count() == 1);

    // A view with no camera draws no particles.
    const rendering_engine::frame_context ctx{};
    CHECK_FALSE(system.prepare_view(ctx));

    system.update(scene.world);
    CHECK(system.begin_simulation(3));
}

TEST_CASE("particles: a device without compute or indirect draws keeps no particles, and counts the effects alone")
{
    const tests::scoped_log_level quiet{core::logging::verbosity::warn};
    rendering_engine::gpu::backend::null::null_device device;
    device.set_runs_compute(true);
    const tests::material_layouts layouts{device};
    const std::size_t pipelines = device.pipeline_count();
    rendering_engine::particle_system system{device, layouts.scene_frame_layout(), 65536};
    CHECK_FALSE(system.supported());
    CHECK(device.pipeline_count() == pipelines);

    particle_world scene;
    system.update(scene.world);
    CHECK(system.stats().effects == 1);
    CHECK(system.stats().simulated == 0);
    CHECK(system.frame().emitters.empty());
    CHECK_FALSE(system.begin_simulation(1));
}

TEST_CASE("particles: the field collision runs once a frame, after the simulation, with a ready field and an emitter "
          "that collides with it")
{
    rendering_engine::gpu::backend::null::null_device device;
    device.set_runs_compute(true);
    device.set_draws_indirect(true);
    const tests::material_layouts layouts{device};
    rendering_engine::particle_system system{device, layouts.scene_frame_layout(), 65536};
    REQUIRE(system.supported());

    auto effect = std::make_shared<assets::particle_effect>();
    assets::particle_emitter rain{};
    rain.max_particles = 512;
    rain.collision.enabled = true;
    rain.collision.mode = assets::particle_collision_mode::distance_field;
    effect->emitters = {rain};
    rendering_engine::particle_proxy proxy{};
    proxy.effect = effect;
    proxy.emitters.resize(1);
    proxy.emitters[0].spawn_count = 10;
    proxy.delta_seconds = 1.0f / 60.0f;
    rendering_engine::render_world world;
    const auto handle = world.create_particle_effect(proxy);

    rendering_engine::global_distance_field_data field{};
    for (size_t level = 0; level < field.levels.size(); ++level)
    {
        field.levels[level].id = 100 + level;
    }
    const std::unique_ptr<rendering_engine::gpu::command_encoder> encoder = device.create_command_encoder();
    REQUIRE(encoder != nullptr);

    // No field, or one with no ready level: the depth collides alone.
    system.update(world);
    REQUIRE(system.begin_simulation(1));
    CHECK_FALSE(system.begin_field_collision(1));
    system.update(world);
    REQUIRE(system.begin_simulation(2, &field));
    CHECK_FALSE(system.begin_field_collision(2));

    // A ready level: once, in the view that simulated.
    field.ready = 1;
    system.update(world);
    CHECK_FALSE(system.begin_field_collision(3));
    REQUIRE(system.begin_simulation(3, &field));
    REQUIRE(system.begin_field_collision(3));
    CHECK_FALSE(system.begin_field_collision(3));
    const std::size_t before = device.dispatch_count();
    system.record_field_collision(*encoder);
    CHECK(device.dispatch_count() == before + 1);

    // An emitter colliding with the depth does not run it.
    rain.collision.mode = assets::particle_collision_mode::depth;
    auto depth_effect = std::make_shared<assets::particle_effect>();
    depth_effect->emitters = {rain};
    world.destroy_particle_effect(handle);
    proxy.effect = depth_effect;
    world.create_particle_effect(proxy);
    system.update(world);
    REQUIRE(system.begin_simulation(4, &field));
    CHECK_FALSE(system.begin_field_collision(4));
    CHECK(device.pipeline_errors().empty());
}
