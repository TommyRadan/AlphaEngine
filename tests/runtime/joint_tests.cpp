// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <deque>
#include <string>

#include <core/event_engine.hpp>
#include <core/job_pool.hpp>
#include <core/math/constants.hpp>
#include <core/math/quat.hpp>
#include <core/math/vec3.hpp>
#include <runtime/components/joint_component.hpp>
#include <runtime/node.hpp>
#include <runtime/physics/physics_body.hpp>
#include <runtime/physics/physics_world.hpp>
#include <runtime/scene.hpp>

// The joints, like the bodies, are registered through the world's attach calls with the heap state a
// joint_component would own, so the world runs without the engine.

namespace
{
    namespace math = core::math;
    namespace physics = runtime::physics;

    constexpr double k_step_seconds = 1.0 / 60.0;

    struct joint_fixture
    {
        joint_fixture()
        {
            scene.init();
            world.init(&events, jobs);
        }

        ~joint_fixture()
        {
            world.quit();
            scene.quit();
        }

        joint_fixture(const joint_fixture&) = delete;
        joint_fixture& operator=(const joint_fixture&) = delete;

        // A static box of @p half_extents at @p center, named @p name, under @p parent.
        runtime::node& add_box(const math::vec3& center,
                               const math::vec3& half_extents,
                               const char* name = "",
                               runtime::node* parent = nullptr)
        {
            runtime::node& box = scene.create_node(core::string_id{name}, parent);
            box.transform.set_position(center);
            physics::collider_state& shape = colliders.emplace_back();
            shape.settings.fit_to_mesh = false;
            shape.settings.half_extents = half_extents;
            world.attach(box, shape);
            return box;
        }

        // A dynamic box of @p half_extents and @p mass at @p center.
        runtime::node& add_body(const math::vec3& center,
                                const math::vec3& half_extents,
                                float mass = 10.0f,
                                const char* name = "",
                                runtime::node* parent = nullptr)
        {
            runtime::node& box = add_box(center, half_extents, name, parent);
            physics::rigidbody_state& body = rigidbodies.emplace_back();
            body.settings.mass = mass;
            body.settings.linear_damping = 0.0f;
            body.settings.angular_damping = 0.0f;
            world.attach(box, body);
            return box;
        }

        physics::joint_state& add_joint(runtime::node& owner, const physics::joint_settings& settings)
        {
            physics::joint_state& state = joints.emplace_back();
            state.settings = settings;
            world.attach(owner, state);
            return state;
        }

        // The rigidbody state of the @p index th body add_body made.
        physics::rigidbody_state& body(std::size_t index)
        {
            return rigidbodies[index];
        }

        void step(double seconds)
        {
            const auto count = static_cast<int>(std::lround(seconds / k_step_seconds));
            for (int i = 0; i < count; ++i)
            {
                world.step(k_step_seconds);
            }
            world.interpolate(1.0f);
        }

        core::event_bus events;
        core::job_pool jobs;
        runtime::scene scene;
        // The component state the world points at; deques keep its addresses stable while it grows.
        std::deque<physics::collider_state> colliders;
        std::deque<physics::rigidbody_state> rigidbodies;
        std::deque<physics::joint_state> joints;
        physics::world world;
    };

    // A door: a static post named "post" at the origin and a dynamic slab beside it along +X, hinged to the post
    // about +Z at the slab's edge on the post.
    struct door
    {
        explicit door(joint_fixture& fixture, const physics::joint_settings& extra = {})
            : post{fixture.add_box(math::vec3{0.0f, 0.0f, 1.0f}, math::vec3{0.05f, 0.05f, 1.0f}, "post")},
              slab{fixture.add_body(math::vec3{0.6f, 0.0f, 1.0f}, math::vec3{0.5f, 0.05f, 0.9f}, 20.0f)},
              slab_body{fixture.body(fixture.rigidbodies.size() - 1)}, hinge{make(fixture, extra)}
        {
        }

        physics::joint_state& make(joint_fixture& fixture, physics::joint_settings settings) const
        {
            settings.type = physics::joint_type::hinge;
            settings.connected = "post";
            settings.anchor = math::vec3{-0.55f, 0.0f, 0.0f};
            settings.axis = math::vec3{0.0f, 0.0f, 1.0f};
            settings.normal = math::vec3{1.0f, 0.0f, 0.0f};
            return fixture.add_joint(slab, settings);
        }

        // Spins the slab about the hinge at @p speed (radians per second about +Z): its centre moves on the circle
        // about the hinge as it turns.
        void spin(float speed) const
        {
            slab_body.angular_velocity = math::vec3{0.0f, 0.0f, speed};
            slab_body.linear_velocity = math::vec3{0.0f, 0.55f * speed, 0.0f};
            slab_body.velocity_dirty = true;
        }

        // Where the slab's hinge edge is now.
        math::vec3 edge() const
        {
            return slab.world_position() + slab.transform.get_quaternion() * math::vec3{-0.55f, 0.0f, 0.0f};
        }

        runtime::node& post;
        runtime::node& slab;
        physics::rigidbody_state& slab_body;
        physics::joint_state& hinge;
    };

    float angle_between(const math::vec3& a, const math::vec3& b)
    {
        const float cosine = std::clamp(math::dot(math::normalize(a), math::normalize(b)), -1.0f, 1.0f);
        return std::acos(cosine) * 180.0f / math::pi;
    }
} // namespace

TEST_CASE("joints: DIAG a free body spins the way its angular velocity says")
{
    joint_fixture fixture;
    fixture.world.set_gravity(math::vec3{});
    runtime::node& slab = fixture.add_body(math::vec3{0.6f, 0.0f, 1.0f}, math::vec3{0.5f, 0.05f, 0.9f}, 20.0f);
    fixture.step(k_step_seconds);
    fixture.world.diag_body(slab, "free after 1 step");
    fixture.body(0).angular_velocity = math::vec3{0.0f, 0.0f, -3.0f};
    fixture.body(0).velocity_dirty = true;
    for (int i = 0; i < 5; ++i)
    {
        fixture.world.step(k_step_seconds);
        fixture.world.diag_body(slab, "free spinning");
    }
    fixture.world.interpolate(1.0f);
    const math::quat q = slab.transform.get_quaternion();
    MESSAGE("DIAG free node rotation w ", q.w, " x ", q.x, " y ", q.y, " z ", q.z);
    // Five steps at -3 rad/s about +Z: -0.25 rad.
    CHECK(q.z == doctest::Approx(std::sin(-0.125f)).epsilon(0.01));
}

TEST_CASE("joints: a hinged door swings about its hinge and stops at its limits")
{
    joint_fixture fixture;
    physics::joint_settings limits;
    limits.limits_enabled = true;
    limits.limit_min = -90.0f;
    limits.limit_max = 0.0f;
    door d{fixture, limits};

    fixture.step(k_step_seconds);
    CHECK(fixture.world.joint_count() == 1);
    CHECK(d.hinge.simulated);
    CHECK(d.hinge.position == doctest::Approx(0.0f).epsilon(0.01));

    // Pushed open: it turns about the hinge, gravity aside, and stops at -90 degrees.
    d.spin(-3.0f);
    float widest = 0.0f;
    for (int i = 0; i < 60; ++i)
    {
        fixture.world.step(k_step_seconds);
        widest = std::min(widest, d.hinge.position);
    }
    fixture.world.interpolate(1.0f);
    CHECK(widest == doctest::Approx(-90.0f).epsilon(0.02));
    CHECK(d.hinge.position > -90.5f);
    CHECK(math::distance(d.edge(), math::vec3{0.05f, 0.0f, 1.0f}) < 0.05f);
    // Held up by the hinge alone.
    CHECK(d.slab.world_position().z == doctest::Approx(1.0f).epsilon(0.02));

    // Pushed the other way, it does not swing past its closed position.
    d.spin(6.0f);
    float most_open = -180.0f;
    for (int i = 0; i < 120; ++i)
    {
        fixture.world.step(k_step_seconds);
        most_open = std::max(most_open, d.hinge.position);
    }
    CHECK(most_open < 3.0f);
}

TEST_CASE("joints: a hinge's motor drives it at a velocity and towards an angle")
{
    joint_fixture fixture;
    physics::joint_settings motor;
    motor.motor = physics::motor_mode::velocity;
    motor.motor_target = 45.0f;
    door d{fixture, motor};

    fixture.step(1.0);
    CHECK(d.hinge.position == doctest::Approx(45.0f).epsilon(0.1));

    // A change of the motor applies in place.
    d.hinge.settings.motor = physics::motor_mode::position;
    d.hinge.settings.motor_target = -30.0f;
    fixture.step(4.0);
    CHECK(d.hinge.position == doctest::Approx(-30.0f).epsilon(0.05));
    CHECK(fixture.world.joint_count() == 1);
}

TEST_CASE("joints: a motorised slider carries a platform between its limits")
{
    joint_fixture fixture;
    runtime::node& platform = fixture.add_body(math::vec3{0.0f, 0.0f, 2.0f}, math::vec3{1.0f, 1.0f, 0.1f}, 100.0f);
    physics::joint_settings settings;
    settings.type = physics::joint_type::slider;
    settings.axis = math::vec3{1.0f, 0.0f, 0.0f};
    settings.normal = math::vec3{0.0f, 1.0f, 0.0f};
    settings.limits_enabled = true;
    settings.limit_min = 0.0f;
    settings.limit_max = 3.0f;
    settings.motor = physics::motor_mode::velocity;
    settings.motor_target = 1.0f;
    settings.motor_max_force = 5000.0f;
    physics::joint_state& slider = fixture.add_joint(platform, settings);

    fixture.step(1.0);
    CHECK(slider.position == doctest::Approx(1.0f).epsilon(0.1));
    // The slider holds it against gravity and keeps it from turning.
    CHECK(platform.world_position().z == doctest::Approx(2.0f).epsilon(0.01));
    CHECK(platform.world_position().y == doctest::Approx(0.0f));

    fixture.step(4.0);
    CHECK(slider.position == doctest::Approx(3.0f).epsilon(0.02));
    CHECK(platform.world_position().x == doctest::Approx(3.0f).epsilon(0.02));

    slider.settings.motor = physics::motor_mode::position;
    slider.settings.motor_target = 1.5f;
    fixture.step(4.0);
    CHECK(slider.position == doctest::Approx(1.5f).epsilon(0.05));
}

TEST_CASE("joints: a chain of distance joints hangs from a hook")
{
    joint_fixture fixture;
    runtime::node& hook = fixture.add_box(math::vec3{0.0f, 0.0f, 5.0f}, math::vec3{0.1f, 0.1f, 0.1f}, "hook");
    constexpr int k_links = 6;
    constexpr float k_link = 0.4f;
    std::deque<physics::joint_state*> links;
    runtime::node* previous = &hook;
    runtime::node* last = nullptr;
    for (int i = 0; i < k_links; ++i)
    {
        const std::string name = "link " + std::to_string(i);
        const float center = 5.0f - 0.1f - (static_cast<float>(i) + 0.5f) * k_link;
        runtime::node& link =
            fixture.add_body(math::vec3{0.0f, 0.0f, center}, math::vec3{0.05f, 0.05f, 0.15f}, 1.0f, name.c_str());
        physics::joint_settings settings;
        settings.type = physics::joint_type::distance;
        settings.connected = std::string{previous->name().c_str()};
        settings.anchor = math::vec3{0.0f, 0.0f, 0.5f * k_link};
        settings.auto_connected_anchor = false;
        settings.connected_anchor = math::vec3{0.0f, 0.0f, previous == &hook ? -0.1f : -0.5f * k_link};
        settings.min_distance = 0.0f;
        settings.max_distance = 0.02f;
        links.push_back(&fixture.add_joint(link, settings));
        previous = &link;
        last = &link;
    }

    fixture.step(k_step_seconds);
    CHECK(fixture.world.joint_count() == k_links);

    // Kicked sideways, the chain swings and stays together.
    fixture.body(k_links - 1).linear_velocity = math::vec3{4.0f, 0.0f, 0.0f};
    fixture.body(k_links - 1).velocity_dirty = true;
    float longest = 0.0f;
    for (int i = 0; i < 240; ++i)
    {
        fixture.world.step(k_step_seconds);
        for (const physics::joint_state* link : links)
        {
            longest = std::max(longest, link->position);
        }
    }
    CHECK(longest < 0.1f);
    // Damped, it comes to rest.
    for (int i = 0; i < k_links; ++i)
    {
        fixture.body(static_cast<std::size_t>(i)).settings.linear_damping = 0.5f;
        fixture.body(static_cast<std::size_t>(i)).settings.angular_damping = 0.5f;
    }
    fixture.step(8.0);
    REQUIRE(last != nullptr);
    // Hanging at rest below the hook, about as long as the chain.
    CHECK(std::fabs(last->world_position().x) < 0.1f);
    // Each link's joint lets it hang up to 2 cm further, and the solver stretches the chain a little more.
    const float hanging = 5.0f - 0.1f - (static_cast<float>(k_links) - 0.5f) * k_link;
    CHECK(last->world_position().z < hanging);
    CHECK(last->world_position().z > hanging - static_cast<float>(k_links) * 0.02f - 0.1f);
}

TEST_CASE("joints: a cone keeps a pendulum's swing within its angle")
{
    joint_fixture fixture;
    runtime::node& bob = fixture.add_body(math::vec3{0.0f, 0.0f, 4.0f}, math::vec3{0.1f, 0.1f, 0.5f}, 5.0f);
    physics::joint_settings settings;
    settings.type = physics::joint_type::cone;
    settings.anchor = math::vec3{0.0f, 0.0f, 1.0f};
    settings.axis = math::vec3{0.0f, 0.0f, -1.0f};
    settings.normal = math::vec3{1.0f, 0.0f, 0.0f};
    settings.cone_angle_y = 30.0f;
    settings.cone_angle_z = 30.0f;
    physics::joint_state& cone = fixture.add_joint(bob, settings);
    fixture.step(k_step_seconds);
    REQUIRE(cone.simulated);

    fixture.body(0).angular_velocity = math::vec3{8.0f, 3.0f, 0.0f};
    fixture.body(0).velocity_dirty = true;
    float widest = 0.0f;
    for (int i = 0; i < 180; ++i)
    {
        fixture.world.step(k_step_seconds);
        fixture.world.interpolate(1.0f);
        widest = std::max(
            widest,
            angle_between(bob.transform.get_quaternion() * math::vec3{0.0f, 0.0f, 1.0f}, math::vec3{0.0f, 0.0f, 1.0f}));
        // The anchor stays on the pivot.
        CHECK(math::distance(bob.world_position() + bob.transform.get_quaternion() * math::vec3{0.0f, 0.0f, 1.0f},
                             math::vec3{0.0f, 0.0f, 5.0f}) < 0.05f);
    }
    CHECK(widest > 10.0f);
    CHECK(widest < 33.0f);
}

TEST_CASE("joints: a six-DOF joint frees only the axes it is asked to")
{
    joint_fixture fixture;
    runtime::node& block = fixture.add_body(math::vec3{0.0f, 0.0f, 3.0f}, math::vec3{0.25f, 0.25f, 0.25f});
    physics::joint_settings settings;
    settings.type = physics::joint_type::six_dof;
    settings.axis = math::vec3{1.0f, 0.0f, 0.0f};
    settings.normal = math::vec3{0.0f, 1.0f, 0.0f};
    settings.free_axes = physics::joint_axis::translation_x;
    settings.linear_min = math::vec3{0.0f, -0.5f, 0.0f};
    settings.linear_max = math::vec3{0.0f, 0.5f, 0.0f};
    fixture.add_joint(block, settings);

    fixture.body(0).linear_velocity = math::vec3{2.0f, 4.0f, 0.0f};
    fixture.body(0).velocity_dirty = true;
    fixture.step(1.0);
    // Free along X, limited along Y, locked along Z against gravity.
    CHECK(block.world_position().x == doctest::Approx(2.0f).epsilon(0.05));
    CHECK(block.world_position().y == doctest::Approx(0.5f).epsilon(0.05));
    CHECK(block.world_position().z == doctest::Approx(3.0f).epsilon(0.01));
    CHECK(angle_between(block.transform.get_quaternion() * math::vec3{1.0f, 0.0f, 0.0f}, math::vec3{1.0f, 0.0f, 0.0f}) <
          1.0f);
}

TEST_CASE("joints: a fixed joint welds a body in place without its shapes colliding")
{
    joint_fixture fixture;
    fixture.add_box(math::vec3{0.0f, 0.0f, 2.0f}, math::vec3{0.5f, 0.5f, 0.5f}, "wall");
    // Overlapping the wall: the solver would push it out if the two collided.
    runtime::node& bracket = fixture.add_body(math::vec3{0.6f, 0.0f, 2.0f}, math::vec3{0.2f, 0.2f, 0.2f});
    physics::joint_settings settings;
    settings.type = physics::joint_type::fixed;
    settings.connected = "wall";
    fixture.add_joint(bracket, settings);
    int collisions = 0;
    fixture.body(0).listeners.add_collision([&collisions](const physics::collision_event&) { ++collisions; });

    fixture.step(2.0);
    CHECK(collisions == 0);
    CHECK(math::distance(bracket.world_position(), math::vec3{0.6f, 0.0f, 2.0f}) < 0.01f);
}

TEST_CASE("joints: bodies a joint lets collide do")
{
    joint_fixture fixture;
    fixture.add_box(math::vec3{0.0f, 0.0f, 2.0f}, math::vec3{0.5f, 0.5f, 0.5f}, "wall");
    runtime::node& bracket = fixture.add_body(math::vec3{0.6f, 0.0f, 2.0f}, math::vec3{0.2f, 0.2f, 0.2f});
    physics::joint_settings settings;
    settings.type = physics::joint_type::distance;
    settings.connected = "wall";
    settings.collide_connected = true;
    fixture.add_joint(bracket, settings);
    int collisions = 0;
    fixture.body(0).listeners.add_collision([&collisions](const physics::collision_event&) { ++collisions; });

    fixture.step(0.5);
    CHECK(collisions > 0);
}

TEST_CASE("joints: a joint ties to the nearest node of its connected name")
{
    joint_fixture fixture;
    // Two instances of the same pendulum, each with a hook named "hook".
    std::deque<physics::joint_state*> joints;
    for (const float x : {0.0f, 10.0f})
    {
        runtime::node& root = fixture.scene.create_node(core::string_id{"pendulum"});
        root.transform.set_position(math::vec3{x, 0.0f, 0.0f});
        fixture.add_box(math::vec3{0.0f, 0.0f, 5.0f}, math::vec3{0.1f, 0.1f, 0.1f}, "hook", &root);
        runtime::node& bob =
            fixture.add_body(math::vec3{0.0f, 0.0f, 4.0f}, math::vec3{0.1f, 0.1f, 0.1f}, 1.0f, "bob", &root);
        physics::joint_settings settings;
        settings.type = physics::joint_type::distance;
        settings.connected = "hook";
        settings.auto_connected_anchor = false;
        joints.push_back(&fixture.add_joint(bob, settings));
    }
    fixture.step(k_step_seconds);
    REQUIRE(fixture.world.joint_count() == 2);
    // Each bob is held a metre from its own hook, not ten.
    for (const physics::joint_state* joint : joints)
    {
        CHECK(joint->position == doctest::Approx(1.0f).epsilon(0.01));
    }
}

TEST_CASE("joints: a joint waits for its bodies and leaves with them")
{
    joint_fixture fixture;
    door d{fixture};
    physics::joint_settings missing;
    missing.connected = "nowhere";
    runtime::node& loose = fixture.add_body(math::vec3{5.0f, 0.0f, 1.0f}, math::vec3{0.1f, 0.1f, 0.1f});
    physics::joint_state& unmade = fixture.add_joint(loose, missing);

    fixture.step(k_step_seconds);
    CHECK(fixture.world.joint_count() == 1);
    CHECK_FALSE(unmade.simulated);

    // Turn the door, then take its post out: the joint goes at once.
    d.spin(1.0f);
    fixture.step(0.5);
    const float turned = d.hinge.position;
    CHECK(turned > 10.0f);
    fixture.colliders[0].active = false;
    fixture.world.refresh_active(d.post);
    CHECK(fixture.world.joint_count() == 0);
    CHECK_FALSE(d.hinge.simulated);

    // Back, it is made again from the frames it was first made with, so it reads the same angle.
    fixture.colliders[0].active = true;
    fixture.world.refresh_active(d.post);
    d.spin(0.0f);
    fixture.world.step(k_step_seconds);
    CHECK(fixture.world.joint_count() == 1);
    CHECK(d.hinge.position == doctest::Approx(turned).epsilon(0.1));

    // Disabling the joint takes it out too.
    d.hinge.active = false;
    fixture.world.refresh_active(d.hinge);
    CHECK(fixture.world.joint_count() == 0);
    d.hinge.active = true;
    fixture.world.step(k_step_seconds);
    CHECK(fixture.world.joint_count() == 1);

    // Unregistered, it is gone for good.
    fixture.world.detach(d.hinge);
    CHECK(fixture.world.joint_count() == 0);
    CHECK(d.hinge.attached == nullptr);
    fixture.world.step(k_step_seconds);
    CHECK(fixture.world.joint_count() == 0);
}

TEST_CASE("joints: a connected node named directly wins over the name")
{
    joint_fixture fixture;
    runtime::node& near_hook = fixture.add_box(math::vec3{0.0f, 0.0f, 5.0f}, math::vec3{0.1f, 0.1f, 0.1f}, "hook");
    runtime::node& far_hook = fixture.add_box(math::vec3{3.0f, 0.0f, 5.0f}, math::vec3{0.1f, 0.1f, 0.1f});
    runtime::node& bob = fixture.add_body(math::vec3{0.0f, 0.0f, 4.0f}, math::vec3{0.1f, 0.1f, 0.1f});
    physics::joint_settings settings;
    settings.type = physics::joint_type::distance;
    settings.connected = "hook";
    settings.auto_connected_anchor = false;
    physics::joint_state& joint = fixture.add_joint(bob, settings);
    joint.connected_node = far_hook.handle();

    fixture.step(k_step_seconds);
    CHECK(joint.position == doctest::Approx(std::sqrt(10.0f)).epsilon(0.01));
    CHECK(math::distance(near_hook.world_position(), math::vec3{0.0f, 0.0f, 5.0f}) < 1.0e-5f);

    // Destroyed, it leaves the joint unmade rather than falling back to the name. Its collider goes first, as a
    // collider component's on_destroy unregisters it.
    fixture.world.detach(fixture.colliders[1]);
    fixture.scene.destroy_node(far_hook);
    fixture.scene.apply_deferred();
    fixture.step(k_step_seconds);
    CHECK_FALSE(joint.simulated);
}

TEST_CASE("joints: the debug wireframe draws every joint")
{
    joint_fixture fixture;
    physics::joint_settings limits;
    limits.limits_enabled = true;
    limits.limit_min = -90.0f;
    door d{fixture, limits};
    std::vector<math::vec3> positions;
    std::vector<math::vec3> colors;
    fixture.world.debug_lines(positions, colors);
    const std::size_t before = positions.size();
    fixture.step(k_step_seconds);
    positions.clear();
    colors.clear();
    fixture.world.debug_lines(positions, colors);
    CHECK(positions.size() > before);
    CHECK(positions.size() == colors.size());
    CHECK(std::count(colors.begin(), colors.end(), math::vec3{1.0f, 0.3f, 1.0f}) > 0);
    CHECK(std::count(colors.begin(), colors.end(), math::vec3{1.0f, 0.85f, 0.2f}) > 0);
}

TEST_CASE("joints: a joint component names the node it is tied to and keeps its motor's mode")
{
    joint_fixture fixture;
    runtime::node& post = fixture.scene.create_node(core::string_id{"post"});
    runtime::joint_component joint;
    CHECK(joint.type() == physics::joint_type::hinge);
    CHECK(joint.connected().empty());

    joint.set_connected_node(&post);
    CHECK(joint.connected_node() == &post);
    CHECK(joint.connected() == "post");
    // Naming another drops the node set directly.
    joint.set_connected("frame");
    CHECK(joint.connected_node() == nullptr);
    CHECK(joint.connected() == "frame");
    joint.set_connected_node(nullptr);
    CHECK(joint.connected().empty());

    joint.set_limits(-30.0f, 60.0f);
    CHECK(joint.settings().limits_enabled);
    CHECK(joint.settings().limit_min == -30.0f);
    CHECK(joint.settings().limit_max == 60.0f);
    joint.set_motor(physics::motor_mode::velocity, 90.0f);
    joint.set_motor_target(45.0f);
    CHECK(joint.motor() == physics::motor_mode::velocity);
    CHECK(joint.motor_target() == 45.0f);
    CHECK_FALSE(joint.is_simulated());

    // Moving the component moves its settings with it.
    runtime::joint_component moved{std::move(joint)};
    CHECK(moved.motor() == physics::motor_mode::velocity);
}
