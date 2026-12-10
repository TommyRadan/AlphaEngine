// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <optional>
#include <utility>
#include <vector>

#include <core/event_engine.hpp>
#include <core/job_pool.hpp>
#include <core/math/mat4.hpp>
#include <core/math/quat.hpp>
#include <core/math/vec3.hpp>
#include <rendering_engine/render_world.hpp>
#include <runtime/components/buoyancy_component.hpp>
#include <runtime/components/collider_component.hpp>
#include <runtime/components/rigidbody_component.hpp>
#include <runtime/components/water_component.hpp>
#include <runtime/engine_services.hpp>
#include <runtime/node.hpp>
#include <runtime/physics/buoyancy.hpp>
#include <runtime/physics/physics_body.hpp>
#include <runtime/physics/physics_world.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_manager.hpp>

// The forces of runtime/physics/buoyancy.hpp worked out by hand, then
// bodies floated by the buoyancy component in a scene whose services hold a
// physics world, stepped as the engine's fixed stage would.

namespace
{
    namespace math = core::math;
    namespace physics = runtime::physics;

    constexpr float k_gravity = 9.81f;
    constexpr math::vec3 k_down{0.0f, 0.0f, -k_gravity};

    struct force_totals
    {
        math::vec3 force{0.0f, 0.0f, 0.0f};
        math::vec3 torque{0.0f, 0.0f, 0.0f};
    };

    // The forces' sum, and their moment about @p about.
    force_totals total(const std::vector<physics::buoyancy_force>& forces, const math::vec3& about)
    {
        force_totals sum;
        for (const physics::buoyancy_force& entry : forces)
        {
            sum.force = sum.force + entry.force;
            sum.torque = sum.torque + math::cross(math::vec3{entry.point - about}, entry.force);
        }
        return sum;
    }

    // Still water of density 1000 at the height @p height everywhere.
    physics::buoyancy_surface still_water(float height)
    {
        return [height](double, double) { return std::optional<physics::buoyancy_water>{{height, 1000.0f}}; };
    }

    // A body at @p position, turned by @p rotation, with its centre of mass at its origin.
    physics::buoyancy_body body_at(const math::vec3& position, float mass, const math::quat& rotation = {})
    {
        physics::buoyancy_body body;
        body.world = math::dmat4{math::translate(position) * math::to_mat4(rotation)};
        body.center_of_mass = position;
        body.mass = mass;
        return body;
    }

    // A scene whose services hold a physics world, with water and floating
    // bodies added to it and stepped as the engine's fixed stage would.
    struct buoyancy_fixture
    {
        static constexpr double step_seconds = 1.0 / 64.0;

        buoyancy_fixture()
        {
            physics_world.init(&events, jobs);
            services.physics = &physics_world;
            scenes.init();
        }

        ~buoyancy_fixture()
        {
            scenes.quit();
            physics_world.quit();
        }

        buoyancy_fixture(const buoyancy_fixture&) = delete;
        buoyancy_fixture& operator=(const buoyancy_fixture&) = delete;
        buoyancy_fixture(buoyancy_fixture&&) = delete;
        buoyancy_fixture& operator=(buoyancy_fixture&&) = delete;

        runtime::scene& scene()
        {
            return scenes.persistent_scene();
        }

        // A still lake of @p size metres a side, its surface at the height of @p position.
        runtime::node& add_lake(const math::vec3& position, float size)
        {
            runtime::node& lake = scene().create_node(core::string_id{"lake"});
            lake.transform.set_position(position);
            runtime::water_component water;
            water.size = math::vec2{size, size};
            lake.add_component(std::move(water));
            return lake;
        }

        // A dynamic box of @p half_extents and @p mass at @p position, turned by @p euler, floated by a box of its
        // size.
        runtime::node&
        add_box(const math::vec3& position, const math::vec3& half_extents, float mass, const math::vec3& euler = {})
        {
            runtime::node& box = scene().create_node(core::string_id{"box"});
            box.transform.set_position(position);
            box.transform.set_rotation(euler);
            box.add_component(runtime::rigidbody_component{physics::body_type::dynamic_body, mass});
            box.add_component(runtime::collider_component::box(half_extents));
            runtime::buoyancy_component buoyancy;
            buoyancy.size = half_extents * 2.0f;
            box.add_component(std::move(buoyancy));
            return box;
        }

        void run(double seconds)
        {
            const auto count = static_cast<int>(std::lround(seconds / step_seconds));
            for (int i = 0; i < count; ++i)
            {
                scenes.apply_deferred();
                scenes.propagate_transforms();
                scenes.fixed_update();
                physics_world.step(step_seconds);
            }
            physics_world.interpolate(1.0f);
            scenes.propagate_transforms();
        }

        core::event_bus events;
        core::job_pool jobs;
        physics::world physics_world;
        runtime::engine_services services;
        rendering_engine::render_world world;
        runtime::scene_manager scenes{world, &services};
    };

    // How far, in degrees, @p owner's Z axis leans from the world's.
    float tilt_degrees(const runtime::node& owner)
    {
        const math::mat4 world = owner.world_matrix();
        const float* m = world.data();
        const math::vec3 up = math::normalize(math::vec3{m[8], m[9], m[10]});
        return std::acos(std::clamp(up.z, -1.0f, 1.0f)) * 57.29578f;
    }
} // namespace

TEST_CASE("buoyancy: a box is cut into its halves' centres, each holding an eighth of its volume")
{
    const auto points = physics::buoyancy_box_points(math::vec3{1.0f, 2.0f, 3.0f}, math::vec3{2.0f, 4.0f, 6.0f});
    math::vec3 sum{0.0f, 0.0f, 0.0f};
    for (const physics::buoyancy_point& point : points)
    {
        CHECK(point.volume == doctest::Approx(6.0f));
        CHECK(std::fabs(point.position.x - 1.0f) == doctest::Approx(0.5f));
        CHECK(std::fabs(point.position.y - 2.0f) == doctest::Approx(1.0f));
        CHECK(std::fabs(point.position.z - 3.0f) == doctest::Approx(1.5f));
        sum = sum + point.position;
    }
    CHECK(sum.x == doctest::Approx(8.0f));
    CHECK(sum.y == doctest::Approx(16.0f));
    CHECK(sum.z == doctest::Approx(24.0f));
}

TEST_CASE("buoyancy: a cell's share under water follows the surface up through its height")
{
    CHECK(physics::buoyancy_submerged(0.0f, 1.0f, -0.6f) == doctest::Approx(0.0f));
    CHECK(physics::buoyancy_submerged(0.0f, 1.0f, -0.25f) == doctest::Approx(0.25f));
    CHECK(physics::buoyancy_submerged(0.0f, 1.0f, 0.0f) == doctest::Approx(0.5f));
    CHECK(physics::buoyancy_submerged(0.0f, 1.0f, 0.5f) == doctest::Approx(1.0f));
    CHECK(physics::buoyancy_submerged(0.0f, 1.0f, 3.0f) == doctest::Approx(1.0f));
    // A cell of no height is under or not.
    CHECK(physics::buoyancy_submerged(0.0f, 0.0f, 0.0f) == doctest::Approx(1.0f));
    CHECK(physics::buoyancy_submerged(0.0f, 0.0f, -0.1f) == doctest::Approx(0.0f));
}

TEST_CASE("buoyancy: a level box at its draft is lifted by its weight, straight up through its centre")
{
    // 400 kg in a 1 m cube draws 0.4 m of water: with the surface at 0 its centre is at 0.1.
    const float mass = 400.0f;
    const physics::buoyancy_body body = body_at(math::vec3{3.0f, -2.0f, 0.1f}, mass);
    std::vector<physics::buoyancy_force> forces;
    const float submerged = physics::buoyancy_forces(
        body, math::vec3{0.0f, 0.0f, 0.0f}, math::vec3{1.0f, 1.0f, 1.0f}, 1.0f, k_down, still_water(0.0f), forces);
    CHECK(submerged == doctest::Approx(0.4f));
    // The bottom layer's four cells are under water; the top layer's are dry.
    CHECK(forces.size() == 4);
    const force_totals sum = total(forces, body.center_of_mass);
    CHECK(sum.force.z == doctest::Approx(mass * k_gravity));
    CHECK(sum.force.x == doctest::Approx(0.0f));
    CHECK(sum.force.y == doctest::Approx(0.0f));
    CHECK(math::length(sum.torque) == doctest::Approx(0.0f));

    // Scaled to twice its size along X by its world transform, it displaces twice the water.
    physics::buoyancy_body wide = body;
    wide.world = wide.world * math::scale(math::vec3{2.0f, 1.0f, 1.0f});
    CHECK(physics::buoyancy_forces(wide,
                                   math::vec3{0.0f, 0.0f, 0.0f},
                                   math::vec3{1.0f, 1.0f, 1.0f},
                                   1.0f,
                                   k_down,
                                   still_water(0.0f),
                                   forces) == doctest::Approx(0.4f));
    CHECK(total(forces, body.center_of_mass).force.z == doctest::Approx(2.0f * mass * k_gravity));
}

TEST_CASE("buoyancy: a sunk box is lifted by all of its volume, and one out of the water by none")
{
    const physics::buoyancy_body body = body_at(math::vec3{0.0f, 0.0f, 0.0f}, 100.0f);
    const math::vec3 size{2.0f, 1.0f, 0.5f};
    std::vector<physics::buoyancy_force> forces;
    CHECK(physics::buoyancy_forces(body, math::vec3{}, size, 0.0f, k_down, still_water(10.0f), forces) ==
          doctest::Approx(1.0f));
    CHECK(forces.size() == physics::buoyancy_point_count);
    CHECK(total(forces, body.center_of_mass).force.z == doctest::Approx(1000.0f * k_gravity * 1.0f));

    // The density of the water over each cell counts.
    const physics::buoyancy_surface salt = [](float, float)
    { return std::optional<physics::buoyancy_water>{{10.0f, 1025.0f}}; };
    physics::buoyancy_forces(body, math::vec3{}, size, 0.0f, k_down, salt, forces);
    CHECK(total(forces, body.center_of_mass).force.z == doctest::Approx(1025.0f * k_gravity));

    CHECK(physics::buoyancy_forces(body, math::vec3{}, size, 0.0f, k_down, still_water(-10.0f), forces) ==
          doctest::Approx(0.0f));
    CHECK(forces.empty());
    const physics::buoyancy_surface none = [](float, float) { return std::optional<physics::buoyancy_water>{}; };
    CHECK(physics::buoyancy_forces(body, math::vec3{}, size, 0.0f, k_down, none, forces) == doctest::Approx(0.0f));
    CHECK(forces.empty());
}

TEST_CASE("buoyancy: the water drags a body against its motion and its spin")
{
    const float mass = 100.0f;
    const float drag = 1.5f;
    const math::vec3 size{1.0f, 1.0f, 1.0f};
    physics::buoyancy_body body = body_at(math::vec3{0.0f, 0.0f, -5.0f}, mass);
    std::vector<physics::buoyancy_force> forces;
    physics::buoyancy_forces(body, math::vec3{}, size, drag, k_down, still_water(0.0f), forces);
    const float lift = total(forces, body.center_of_mass).force.z;

    // Wholly under water, the whole mass is dragged at the drag rate.
    body.linear_velocity = math::vec3{3.0f, 0.0f, -2.0f};
    physics::buoyancy_forces(body, math::vec3{}, size, drag, k_down, still_water(0.0f), forces);
    force_totals sum = total(forces, body.center_of_mass);
    CHECK(sum.force.x == doctest::Approx(-3.0f * drag * mass));
    CHECK(sum.force.z == doctest::Approx(lift + 2.0f * drag * mass));

    // Spinning about Z, it is held back by a torque against the spin and no force.
    body.linear_velocity = math::vec3{};
    body.angular_velocity = math::vec3{0.0f, 0.0f, 1.0f};
    physics::buoyancy_forces(body, math::vec3{}, size, drag, k_down, still_water(0.0f), forces);
    sum = total(forces, body.center_of_mass);
    CHECK(sum.force.x == doctest::Approx(0.0f));
    CHECK(sum.force.y == doctest::Approx(0.0f));
    CHECK(sum.force.z == doctest::Approx(lift));
    CHECK(sum.torque.z < -1.0f);
}

TEST_CASE("buoyancy: a raft tipped over is turned back level")
{
    // 800 kg in a 2 x 2 x 0.5 m raft draws 0.2 m of water.
    const math::vec3 size{2.0f, 2.0f, 0.5f};
    std::vector<physics::buoyancy_force> forces;
    for (const float degrees : {10.0f, -10.0f, 30.0f})
    {
        CAPTURE(degrees);
        const math::quat tipped = math::quat_from_euler(math::vec3{degrees / 57.29578f, 0.0f, 0.0f});
        const physics::buoyancy_body body = body_at(math::vec3{0.0f, 0.0f, 0.05f}, 800.0f, tipped);
        physics::buoyancy_forces(body, math::vec3{}, size, 0.0f, k_down, still_water(0.0f), forces);
        const float torque = total(forces, body.center_of_mass).torque.x;
        // Tipped about +X, it is turned back about -X; and the other way.
        CHECK(torque * degrees < 0.0f);
    }
}

TEST_CASE("buoyancy component: a box comes to rest on a lake at its draft, and one beside it falls")
{
    buoyancy_fixture fixture;
    fixture.add_lake(math::vec3{0.0f, 0.0f, 2.0f}, 20.0f);
    // 288 kg in a 1.2 x 1.2 x 0.8 m crate draws 0.2 m of water: its centre rests 0.2 m over the surface, a
    // quarter of it under. A crate half again as broad as it is tall floats level at any weight.
    const math::vec3 half_extents{0.6f, 0.6f, 0.4f};
    runtime::node& crate = fixture.add_box(math::vec3{0.0f, 0.0f, 2.5f}, half_extents, 288.0f);
    runtime::node& beside = fixture.add_box(math::vec3{30.0f, 0.0f, 2.5f}, half_extents, 288.0f);
    fixture.run(12.0);

    CHECK(std::fabs(crate.world_matrix().data()[14] - 2.2f) < 0.01f);
    CHECK(tilt_degrees(crate) < 1.0f);
    CHECK(std::fabs(crate.get_component<runtime::buoyancy_component>()->submerged() - 0.25f) < 0.01f);
    CHECK(beside.world_matrix().data()[14] < -100.0f);
    CHECK(beside.get_component<runtime::buoyancy_component>()->submerged() == doctest::Approx(0.0f));
}

TEST_CASE("buoyancy component: a raft dropped tipped over floats back level")
{
    buoyancy_fixture fixture;
    fixture.add_lake(math::vec3{0.0f, 0.0f, 0.0f}, 40.0f);
    runtime::node& raft = fixture.add_box(
        math::vec3{0.0f, 0.0f, 1.0f}, math::vec3{1.0f, 1.0f, 0.25f}, 800.0f, math::vec3{0.5f, 0.0f, 0.0f});
    fixture.scenes.propagate_transforms();
    CHECK(tilt_degrees(raft) > 25.0f);
    fixture.run(15.0);
    CHECK(tilt_degrees(raft) < 2.0f);
    // 800 kg in a 2 x 2 x 0.5 m raft draws 0.2 m of water: its centre rests 0.05 m over the surface.
    CHECK(std::fabs(raft.world_matrix().data()[14] - 0.05f) < 0.02f);
}

TEST_CASE("buoyancy component: a body at rest stays asleep until the water rises under it, and sleeps again settled")
{
    buoyancy_fixture fixture;
    runtime::node& lake = fixture.add_lake(math::vec3{0.0f, 0.0f, 0.0f}, 20.0f);
    // 864 kg in a 1.2 x 1.2 x 0.8 m crate draws 0.6 m of water: its centre rests 0.2 m under the surface.
    runtime::node& crate = fixture.add_box(math::vec3{0.0f, 0.0f, -0.2f}, math::vec3{0.6f, 0.6f, 0.4f}, 864.0f);
    fixture.run(15.0);
    const runtime::rigidbody_component& body = *crate.get_component<runtime::rigidbody_component>();
    CHECK(body.is_sleeping());
    CHECK(std::fabs(crate.world_matrix().data()[14] + 0.2f) < 0.01f);

    // Raised, the lake wakes it, and it comes to rest again at its draft, level, before it falls asleep:
    // the bobbing has died away, not just slowed at a turn.
    lake.transform.set_position(math::vec3{0.0f, 0.0f, 0.5f});
    fixture.run(1.0);
    CHECK_FALSE(body.is_sleeping());
    fixture.run(14.0);
    CHECK(body.is_sleeping());
    CHECK(std::fabs(crate.world_matrix().data()[14] - 0.3f) < 0.005f);
    CHECK(tilt_degrees(crate) < 1.0f);
}
