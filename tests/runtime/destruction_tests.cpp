// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cmath>
#include <cstddef>
#include <optional>
#include <vector>

#include <assets/fracture.hpp>
#include <assets/mesh_generators.hpp>
#include <core/event_engine.hpp>
#include <core/job_pool.hpp>
#include <core/math/vec3.hpp>
#include <core/string_id.hpp>
#include <rendering_engine/render_world.hpp>
#include <runtime/components/collider_component.hpp>
#include <runtime/components/destructible_component.hpp>
#include <runtime/components/rigidbody_component.hpp>
#include <runtime/debris_pool.hpp>
#include <runtime/engine_services.hpp>
#include <runtime/node.hpp>
#include <runtime/physics/physics_events.hpp>
#include <runtime/physics/physics_world.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_manager.hpp>

namespace
{
    namespace math = core::math;
    namespace shapes = assets::mesh_generators;

    constexpr double k_step_seconds = 1.0 / 64.0;

    std::shared_ptr<const runtime::fracture_asset> wall_fracture()
    {
        assets::fracture_settings settings;
        settings.mesh = shapes::cache_key(shapes::box{4.0f, 0.3f, 3.0f});
        settings.pieces = 10;
        settings.seed = 5;
        std::optional<assets::fractured_mesh> mesh = assets::build_fracture(settings);
        REQUIRE(mesh.has_value());
        return runtime::make_fracture(std::move(*mesh));
    }

    // A floor, and a wall 4 m wide, 0.3 m thick and 3 m tall standing on it
    // across the X axis at y = 0, that breaks into a fracture of its own box.
    struct wall_fixture
    {
        wall_fixture()
        {
            physics.init(&events, jobs);
            debris.init(&events);
            services.physics = &physics;
            services.events = &events;
            services.debris = &debris;
            scenes.init();

            runtime::node& floor = scene().create_node(core::string_id{"floor"});
            floor.transform.set_position(math::vec3{0.0f, 0.0f, -0.5f});
            floor.add_component(runtime::collider_component::box(math::vec3{40.0f, 40.0f, 0.5f}));

            wall = &scene().create_node(core::string_id{"wall"});
            wall->transform.set_position(math::vec3{0.0f, 0.0f, 1.5f});
            wall->add_component(runtime::collider_component::box(math::vec3{2.0f, 0.15f, 1.5f}));
            runtime::destructible_settings settings;
            settings.break_impulse = 20.0f;
            settings.debris_lifetime = 6.0f;
            wall->add_component(runtime::destructible_component{wall_fracture(), settings});
        }

        ~wall_fixture()
        {
            debris.quit();
            scenes.quit();
            physics.quit();
        }

        wall_fixture(const wall_fixture&) = delete;
        wall_fixture& operator=(const wall_fixture&) = delete;
        wall_fixture(wall_fixture&&) = delete;
        wall_fixture& operator=(wall_fixture&&) = delete;

        runtime::scene& scene()
        {
            return scenes.persistent_scene();
        }

        runtime::destructible_component& destructible()
        {
            return *wall->get_component<runtime::destructible_component>();
        }

        // A 5 kg ball thrown at the wall's face along +Y at @p speed.
        runtime::node& throw_ball(float speed)
        {
            runtime::node& ball = scene().create_node(core::string_id{"ball"});
            ball.transform.set_position(math::vec3{0.3f, -2.0f, 1.6f});
            ball.add_component(runtime::collider_component::sphere(0.2f));
            runtime::rigidbody_component body{runtime::physics::body_type::dynamic_body, 5.0f};
            body.set_gravity_scale(0.0f);
            body.set_linear_velocity(math::vec3{0.0f, speed, 0.0f});
            ball.add_component(std::move(body));
            return ball;
        }

        void step(double seconds)
        {
            const auto count = static_cast<int>(std::lround(seconds / k_step_seconds));
            for (int i = 0; i < count; ++i)
            {
                physics.step(k_step_seconds);
                debris.update(static_cast<float>(k_step_seconds));
                scenes.apply_deferred();
                physics.interpolate(1.0f);
                scenes.propagate_transforms();
            }
        }

        core::event_bus events;
        core::job_pool jobs;
        runtime::physics::world physics;
        runtime::debris_pool debris;
        runtime::engine_services services;
        rendering_engine::render_world world;
        runtime::scene_manager scenes{world, &services};
        runtime::node* wall{nullptr};
    };
} // namespace

TEST_CASE("destruction: a contact meets a body with the impulse of the two closing on each other")
{
    wall_fixture fixture;
    float impulse = 0.0f;
    const auto heard = fixture.events.subscribe<runtime::physics::collision_event>(
        [&](const runtime::physics::collision_event& event)
        {
            if (event.phase == runtime::physics::contact_phase::enter)
            {
                impulse = std::max(impulse, event.impulse);
            }
        });
    fixture.destructible().set_break_impulse(0.0f);
    fixture.throw_ball(4.0f);
    fixture.step(1.0);
    // A 5 kg ball at 4 m/s against a static wall: 20 newton-seconds.
    CHECK(impulse == doctest::Approx(20.0f).epsilon(0.05));
    CHECK_FALSE(fixture.destructible().is_broken());
}

TEST_CASE("destruction: a light blow leaves the wall whole")
{
    wall_fixture fixture;
    fixture.throw_ball(2.0f);
    fixture.step(1.0);
    CHECK_FALSE(fixture.destructible().is_broken());
    CHECK(fixture.wall->is_active());
    CHECK(fixture.debris.live_pieces() == 0);
}

TEST_CASE("destruction: a wall breaks into pieces when hit, which settle and are cleaned up")
{
    wall_fixture fixture;
    const std::size_t count = fixture.destructible().fracture()->mesh.pieces.size();
    REQUIRE(count >= 6);
    float struck = 0.0f;
    const auto heard = fixture.events.subscribe<runtime::physics::collision_event>(
        [&](const runtime::physics::collision_event& event) { struck = std::max(struck, event.impulse); });
    fixture.throw_ball(12.0f);
    // Up to the step the ball hits in, whose break the pool does right after it.
    for (int i = 0; i < 64 && fixture.debris.breaks() == 0; ++i)
    {
        fixture.step(k_step_seconds);
    }
    REQUIRE(fixture.debris.breaks() == 1);
    // The pieces carry the blow's momentum into the wall, and the ones it struck most.
    float momentum = 0.0f;
    for (runtime::node* piece : fixture.debris.pieces())
    {
        const runtime::rigidbody_component* body = piece->get_component<runtime::rigidbody_component>();
        REQUIRE(body != nullptr);
        momentum += body->mass() * body->linear_velocity().y;
    }
    CHECK(struck >= 50.0f);
    CHECK(momentum >= struck);
    fixture.step(0.5);
    CHECK(fixture.destructible().is_broken());
    CHECK_FALSE(fixture.wall->is_active());
    CHECK(fixture.debris.breaks() == 1);
    CHECK(fixture.debris.live_pieces() == count);

    for (runtime::node* piece : fixture.debris.pieces())
    {
        CHECK(piece->get_component<runtime::collider_component>() != nullptr);
    }

    // They settle on the floor and go to sleep.
    fixture.step(4.5);
    for (runtime::node* piece : fixture.debris.pieces())
    {
        CHECK(piece->world_position().z > -0.05f);
        CHECK(piece->world_position().z < 3.0f);
        CHECK(piece->get_component<runtime::rigidbody_component>()->is_sleeping());
    }
    CHECK(fixture.physics.body_count() >= count);

    // Their lifetime up, the pool takes them back, out of the simulation.
    fixture.step(1.5);
    CHECK(fixture.debris.live_pieces() == 0);
    CHECK(fixture.debris.pooled_pieces() == count);
    for (runtime::node* piece : fixture.debris.pieces())
    {
        CHECK_FALSE(piece->is_active());
    }
}

TEST_CASE("destruction: the pieces in play stay within the budget, and a wall restored breaks into the pool's pieces")
{
    wall_fixture fixture;
    fixture.debris.set_max_pieces(4);
    const std::size_t count = fixture.destructible().fracture()->mesh.pieces.size();
    REQUIRE(fixture.destructible().break_apart(*fixture.wall, math::vec3{0.0f, -0.15f, 1.5f}, math::vec3{}));
    CHECK_FALSE(fixture.destructible().break_apart(*fixture.wall, math::vec3{}, math::vec3{}));
    REQUIRE(count >= 8);
    fixture.step(k_step_seconds);
    // The oldest go beyond the budget, and at most the budget's worth are kept.
    CHECK(fixture.debris.live_pieces() == 4);
    CHECK(fixture.debris.pooled_pieces() == 4);

    // Whole again and broken again: the kept pieces come back, and only the rest are made.
    fixture.destructible().restore(*fixture.wall);
    fixture.scenes.apply_deferred();
    CHECK(fixture.wall->is_active());
    CHECK_FALSE(fixture.destructible().is_broken());
    fixture.debris.set_max_pieces(64);
    const std::size_t nodes_before = fixture.scene().root.children().size();
    REQUIRE(fixture.destructible().break_apart(*fixture.wall, math::vec3{0.0f, -0.15f, 1.5f}, math::vec3{}));
    fixture.step(k_step_seconds);
    CHECK(fixture.debris.breaks() == 2);
    CHECK(fixture.scene().root.children().size() == nodes_before + count - 4);
    CHECK(fixture.debris.live_pieces() == count + 4);
    CHECK(fixture.debris.pooled_pieces() == 0);
}
