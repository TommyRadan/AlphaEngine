// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file physics_fixture.hpp
 * @brief A physics world built without the engine, for the tests of the
 *        physics materials, the collision layers and the queries.
 *
 * The world is brought up against the fixture's own event bus and job
 * pool, and bodies are registered through the world's attach calls with
 * the heap state a rigidbody, collider or character controller component
 * would own.
 */

#pragma once

#include <cmath>
#include <cstdint>
#include <deque>

#include <core/event_engine.hpp>
#include <core/job_pool.hpp>
#include <core/math/dvec3.hpp>
#include <core/math/vec3.hpp>
#include <runtime/node.hpp>
#include <runtime/physics/physics_body.hpp>
#include <runtime/physics/physics_world.hpp>
#include <runtime/scene.hpp>

namespace tests
{
    struct physics_fixture
    {
        static constexpr double step_seconds = 1.0 / 64.0;

        physics_fixture()
        {
            scene.init();
            world.init(&events, jobs);
        }

        ~physics_fixture()
        {
            world.quit();
            scene.quit();
        }

        physics_fixture(const physics_fixture&) = delete;
        physics_fixture& operator=(const physics_fixture&) = delete;
        physics_fixture(physics_fixture&&) = delete;
        physics_fixture& operator=(physics_fixture&&) = delete;

        // A static box of @p half_extents centred at @p center on @p layer.
        runtime::physics::collider_state&
        add_box(const core::math::dvec3& center, const core::math::vec3& half_extents, std::uint32_t layer = 0)
        {
            runtime::node& box = scene.create_node();
            box.transform.set_position(center);
            runtime::physics::collider_state& shape = colliders.emplace_back();
            shape.settings.fit_to_mesh = false;
            shape.settings.half_extents = half_extents;
            shape.settings.layer = layer;
            world.attach(box, shape);
            return shape;
        }

        // A level floor whose top is at z = 0, on @p layer.
        runtime::physics::collider_state& add_floor(std::uint32_t layer = 0)
        {
            return add_box(core::math::vec3{0.0f, 0.0f, -0.5f}, core::math::vec3{40.0f, 40.0f, 0.5f}, layer);
        }

        // A dynamic body of @p mass shaped by @p shape, centred at @p center.
        runtime::physics::rigidbody_state&
        add_body(const core::math::dvec3& center, const runtime::physics::collider_settings& shape, float mass = 10.0f)
        {
            runtime::node& owner = scene.create_node();
            owner.transform.set_position(center);
            runtime::physics::collider_state& collider = colliders.emplace_back();
            collider.settings = shape;
            collider.settings.fit_to_mesh = false;
            runtime::physics::rigidbody_state& body = rigidbodies.emplace_back();
            body.settings.type = runtime::physics::body_type::dynamic_body;
            body.settings.mass = mass;
            world.attach(owner, body);
            world.attach(owner, collider);
            return body;
        }

        // A dynamic unit cube centred at @p center on @p layer.
        runtime::physics::rigidbody_state& add_cube(const core::math::dvec3& center, std::uint32_t layer = 0)
        {
            runtime::physics::collider_settings shape;
            shape.layer = layer;
            return add_body(center, shape);
        }

        // A character standing with its feet at @p feet.
        runtime::physics::character_state& add_character(const core::math::dvec3& feet,
                                                         const runtime::physics::character_settings& settings = {})
        {
            runtime::node& owner = scene.create_node();
            owner.transform.set_position(feet);
            runtime::physics::character_state& state = characters.emplace_back();
            state.settings = settings;
            world.attach(owner, state);
            return state;
        }

        void step(double seconds)
        {
            const auto count = static_cast<int>(std::lround(seconds / step_seconds));
            for (int i = 0; i < count; ++i)
            {
                world.step(step_seconds);
            }
            world.interpolate(1.0f);
        }

        static core::math::dvec3 position(const runtime::physics::rigidbody_state& body)
        {
            return body.owner->transform.get_position();
        }

        core::event_bus events;
        core::job_pool jobs;
        runtime::scene scene;
        // The component state the world points at; deques keep its addresses stable while it grows.
        std::deque<runtime::physics::collider_state> colliders;
        std::deque<runtime::physics::rigidbody_state> rigidbodies;
        std::deque<runtime::physics::character_state> characters;
        runtime::physics::world world;
    };
} // namespace tests
