// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <deque>
#include <optional>

#include <core/math/dvec3.hpp>
#include <core/math/math.hpp>
#include <core/math/ray.hpp>
#include <core/string_id.hpp>
#include <runtime/node.hpp>
#include <runtime/physics/physics_body.hpp>
#include <runtime/physics/physics_vehicle.hpp>
#include <runtime/physics/physics_world.hpp>
#include <tests/runtime/physics_fixture.hpp>

// The physics world in a large world: each case runs with everything placed around the world's origin and
// again 100 km out along X and Y, and the two runs give the same results within a stated tolerance. Jolt is
// built in double precision and the world takes and reports positions in doubles, so nothing far out loses
// the millimetres a float would.

namespace
{
    namespace math = core::math;
    namespace physics = runtime::physics;

    const math::dvec3 k_origin{0.0, 0.0, 0.0};
    const math::dvec3 k_far{100000.0, 100000.0, 0.0};

    // A physics fixture that keeps its vehicles' and joints' state, which leaves the world before the base quits it.
    struct large_world_fixture : tests::physics_fixture
    {
        explicit large_world_fixture(const math::dvec3& at) : origin{at} {}

        ~large_world_fixture()
        {
            for (physics::joint_state& state : joints)
            {
                if (state.attached != nullptr)
                {
                    world.detach(state);
                }
            }
            for (physics::vehicle_state& state : vehicles)
            {
                if (state.attached != nullptr)
                {
                    world.detach(state);
                }
            }
        }

        large_world_fixture(const large_world_fixture&) = delete;
        large_world_fixture& operator=(const large_world_fixture&) = delete;
        large_world_fixture(large_world_fixture&&) = delete;
        large_world_fixture& operator=(large_world_fixture&&) = delete;

        // A level floor whose top is at the origin's height, @p half across.
        void floor(float half = 40.0f)
        {
            add_box(origin + math::vec3{0.0f, 0.0f, -0.5f}, math::vec3{half, half, 0.5f});
        }

        // Where @p target is, relative to the case's origin.
        math::dvec3 relative(const runtime::node& target) const
        {
            return target.world_position() - origin;
        }

        math::dvec3 origin;
        std::deque<physics::vehicle_state> vehicles;
        std::deque<physics::joint_state> joints;
    };

    struct fall_result
    {
        math::dvec3 rest;
        bool sleeping{false};
    };

    // A cube dropped from 3 m onto the floor, three seconds later.
    fall_result fall(const math::dvec3& origin)
    {
        large_world_fixture fixture{origin};
        fixture.floor();
        physics::rigidbody_state& cube = fixture.add_cube(origin + math::vec3{0.0f, 0.0f, 3.0f});
        fixture.step(3.0);
        return fall_result{fixture.relative(*cube.owner), cube.sleeping};
    }

    // A ray along +X at 1 m from the origin into a box 5 m out.
    std::optional<physics::raycast_hit> cast_ray(const math::dvec3& origin, math::dvec3& point)
    {
        large_world_fixture fixture{origin};
        fixture.floor();
        fixture.add_box(origin + math::vec3{5.0f, 0.0f, 1.0f}, math::vec3{0.5f, 0.5f, 0.5f});
        fixture.step(tests::physics_fixture::step_seconds);
        std::optional<physics::raycast_hit> hit =
            fixture.world.raycast(math::dray{origin + math::vec3{0.0f, 0.0f, 1.0f}, math::world_forward}, 20.0f);
        if (hit.has_value())
        {
            point = hit->point - origin;
        }
        return hit;
    }

    // A character walking at 2 m/s for two seconds towards a step 0.25 high, whose edge is 1 m away.
    math::dvec3 climb(const math::dvec3& origin)
    {
        large_world_fixture fixture{origin};
        fixture.floor();
        fixture.add_box(origin + math::vec3{3.0f, 0.0f, 0.125f}, math::vec3{2.0f, 2.0f, 0.125f});
        physics::character_settings settings;
        settings.step_height = 0.35f;
        physics::character_state& character = fixture.add_character(origin, settings);
        fixture.step(0.25);
        character.move_velocity = math::vec3{2.0f, 0.0f, 0.0f};
        fixture.step(2.0);
        return fixture.relative(*character.owner);
    }

    struct drive_result
    {
        float speed{0.0f};
        math::dvec3 position;
    };

    // The default car at full throttle for three seconds from rest.
    drive_result drive(const math::dvec3& origin)
    {
        large_world_fixture fixture{origin};
        fixture.floor(200.0f);
        physics::collider_settings shape;
        shape.half_extents = math::vec3{2.0f, 0.9f, 0.3f};
        physics::rigidbody_state& body = fixture.add_body(origin + math::vec3{-60.0f, 0.0f, 0.9f}, shape, 1500.0f);
        physics::vehicle_state& car = fixture.vehicles.emplace_back();
        fixture.world.attach(*body.owner, car);
        fixture.step(1.0);
        REQUIRE(car.simulated);
        car.input.throttle = 1.0f;
        fixture.step(3.0);
        return drive_result{car.forward_speed, fixture.relative(*body.owner)};
    }

    // A door on a hinge limited to [-90, 0] degrees, swung shut hard; the widest it opens.
    float swing(const math::dvec3& origin)
    {
        large_world_fixture fixture{origin};
        runtime::node& post = fixture.scene.create_node(core::string_id{"post"});
        post.transform.set_position(origin + math::vec3{0.0f, 0.0f, 1.0f});
        physics::collider_state& post_shape = fixture.colliders.emplace_back();
        post_shape.settings.fit_to_mesh = false;
        post_shape.settings.half_extents = math::vec3{0.05f, 0.05f, 1.0f};
        fixture.world.attach(post, post_shape);

        runtime::node& slab = fixture.scene.create_node(core::string_id{"slab"});
        slab.transform.set_position(origin + math::vec3{0.6f, 0.0f, 1.0f});
        physics::collider_state& slab_shape = fixture.colliders.emplace_back();
        slab_shape.settings.fit_to_mesh = false;
        slab_shape.settings.half_extents = math::vec3{0.5f, 0.05f, 0.9f};
        fixture.world.attach(slab, slab_shape);
        physics::rigidbody_state& slab_body = fixture.rigidbodies.emplace_back();
        slab_body.settings.mass = 20.0f;
        slab_body.settings.linear_damping = 0.0f;
        slab_body.settings.angular_damping = 0.0f;
        fixture.world.attach(slab, slab_body);

        physics::joint_state& hinge = fixture.joints.emplace_back();
        hinge.settings.type = physics::joint_type::hinge;
        hinge.settings.connected = "post";
        hinge.settings.anchor = math::vec3{-0.55f, 0.0f, 0.0f};
        hinge.settings.axis = math::vec3{0.0f, 0.0f, 1.0f};
        hinge.settings.normal = math::vec3{1.0f, 0.0f, 0.0f};
        hinge.settings.limits_enabled = true;
        hinge.settings.limit_min = -90.0f;
        hinge.settings.limit_max = 0.0f;
        fixture.world.attach(slab, hinge);
        fixture.world.step(tests::physics_fixture::step_seconds);
        REQUIRE(hinge.simulated);

        slab_body.angular_velocity = math::vec3{0.0f, 0.0f, -3.0f};
        slab_body.linear_velocity = math::vec3{0.0f, -1.65f, 0.0f};
        slab_body.velocity_dirty = true;
        float widest = 0.0f;
        for (int i = 0; i < 64; ++i)
        {
            fixture.world.step(tests::physics_fixture::step_seconds);
            widest = std::min(widest, hinge.position);
        }
        return widest;
    }

    void check_near(const math::dvec3& a, const math::dvec3& b, double tolerance)
    {
        CHECK(std::abs(a.x - b.x) < tolerance);
        CHECK(std::abs(a.y - b.y) < tolerance);
        CHECK(std::abs(a.z - b.z) < tolerance);
    }
} // namespace

TEST_CASE("large world physics: a body falls and comes to rest 100 km out as at the origin")
{
    const fall_result near = fall(k_origin);
    const fall_result far = fall(k_far);
    // On the floor, half its size up, less what the contacts let it sink.
    CHECK(std::abs(near.rest.z - 0.5) < 0.03);
    CHECK(near.sleeping);
    CHECK(far.sleeping);
    // Within a millimetre.
    check_near(far.rest, near.rest, 1.0e-3);
}

TEST_CASE("large world physics: a raycast hits 100 km out as at the origin")
{
    math::dvec3 near_point;
    math::dvec3 far_point;
    const std::optional<physics::raycast_hit> near = cast_ray(k_origin, near_point);
    const std::optional<physics::raycast_hit> far = cast_ray(k_far, far_point);
    REQUIRE(near.has_value());
    REQUIRE(far.has_value());
    CHECK(near->distance == doctest::Approx(4.5f).epsilon(1.0e-3));
    // Within a tenth of a millimetre.
    CHECK(std::abs(far->distance - near->distance) < 1.0e-4f);
    check_near(far_point, near_point, 1.0e-4);
    check_near(near_point, math::dvec3{4.5, 0.0, 1.0}, 1.0e-4);
}

TEST_CASE("large world physics: a character steps up a ledge 100 km out as at the origin")
{
    const math::dvec3 near = climb(k_origin);
    const math::dvec3 far = climb(k_far);
    CHECK(near.x > 2.0);
    CHECK(near.z == doctest::Approx(0.25).epsilon(0.05));
    // Within a centimetre.
    check_near(far, near, 1.0e-2);
}

TEST_CASE("large world physics: a vehicle accelerates 100 km out as at the origin")
{
    const drive_result near = drive(k_origin);
    const drive_result far = drive(k_far);
    CHECK(near.speed > 8.0f);
    // Within 1 % of its speed and 5 cm of its place.
    CHECK(far.speed == doctest::Approx(near.speed).epsilon(0.01));
    check_near(far.position, near.position, 0.05);
}

TEST_CASE("large world physics: a hinge stops at its limit 100 km out as at the origin")
{
    const float near = swing(k_origin);
    const float far = swing(k_far);
    CHECK(near == doctest::Approx(-90.0f).epsilon(0.02));
    // Within half a degree.
    CHECK(std::abs(far - near) < 0.5f);
}
