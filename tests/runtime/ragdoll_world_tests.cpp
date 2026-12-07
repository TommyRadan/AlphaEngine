// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <deque>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <assets/ragdoll.hpp>
#include <core/event_engine.hpp>
#include <core/job_pool.hpp>
#include <core/math/math.hpp>
#include <runtime/animation/skeleton.hpp>
#include <runtime/node.hpp>
#include <runtime/physics/physics_body.hpp>
#include <runtime/physics/physics_world.hpp>
#include <runtime/physics/ragdoll.hpp>
#include <runtime/scene.hpp>

// The ragdolls are registered through the world's attach calls with the heap state a ragdoll component would own,
// their targets written by hand, so the world runs without the engine or an animator.

namespace
{
    namespace math = core::math;
    namespace physics = runtime::physics;
    using runtime::animation::no_joint;
    using runtime::animation::skeleton_joint;

    constexpr double k_step_seconds = 1.0 / 60.0;

    skeleton_joint joint(const char* name, std::size_t parent, const math::vec3& translation)
    {
        return skeleton_joint{
            name, parent, math::trs{math::vec3{translation}, math::quat{}, math::vec3{1.0f, 1.0f, 1.0f}}};
    }

    // A small figure standing on the engine's +Z, its feet at the origin of its model: the hips, a spine, a head,
    // one arm reaching out along +Y and one leg.
    std::shared_ptr<const physics::ragdoll_definition> figure()
    {
        const runtime::animation::skeleton skeleton{std::vector<skeleton_joint>{
            joint("hips", no_joint, math::vec3{0.0f, 0.0f, 1.0f}),
            joint("spine", 0, math::vec3{0.0f, 0.0f, 0.3f}),
            joint("head", 1, math::vec3{0.0f, 0.0f, 0.4f}),
            joint("arm", 1, math::vec3{0.0f, 0.2f, 0.25f}),
            joint("hand", 3, math::vec3{0.0f, 0.4f, 0.0f}),
            joint("leg", 0, math::vec3{0.0f, 0.1f, -0.1f}),
            joint("foot", 5, math::vec3{0.0f, 0.0f, -0.8f}),
        }};
        assets::ragdoll asset;
        asset.angular_damping = 0.2f;
        assets::ragdoll_part& hips = asset.parts.emplace_back();
        hips.joint = "hips";
        hips.shape = assets::ragdoll_shape::box;
        hips.half_extents = math::vec3{0.12f, 0.15f, 0.1f};
        hips.mass = 10.0f;
        assets::ragdoll_part& spine = asset.parts.emplace_back();
        spine.joint = "spine";
        spine.radius = 0.1f;
        spine.mass = 8.0f;
        assets::ragdoll_part& head = asset.parts.emplace_back();
        head.joint = "head";
        head.shape = assets::ragdoll_shape::sphere;
        head.radius = 0.1f;
        head.center = math::vec3{0.0f, 0.0f, 0.1f};
        head.mass = 4.0f;
        assets::ragdoll_part& arm = asset.parts.emplace_back();
        arm.joint = "arm";
        arm.radius = 0.05f;
        arm.mass = 2.0f;
        assets::ragdoll_part& leg = asset.parts.emplace_back();
        leg.joint = "leg";
        leg.radius = 0.07f;
        leg.mass = 6.0f;
        leg.constraint = assets::ragdoll_constraint::hinge;
        leg.axis = math::vec3{0.0f, 1.0f, 0.0f};
        leg.limit_min = -10.0f;
        leg.limit_max = 120.0f;
        std::string error;
        std::optional<physics::ragdoll_definition> definition = physics::resolve_ragdoll(asset, skeleton, &error);
        REQUIRE_MESSAGE(definition.has_value(), error);
        return std::make_shared<const physics::ragdoll_definition>(std::move(*definition));
    }

    // Every part where the bind pose puts it, moved by @p offset.
    std::vector<physics::ragdoll_part_pose> bind_targets(const physics::ragdoll_definition& definition,
                                                         const math::vec3& offset = {})
    {
        std::vector<physics::ragdoll_part_pose> targets;
        for (const physics::ragdoll_part_definition& part : definition.parts)
        {
            targets.push_back(physics::ragdoll_part_pose{part.bind_position + offset, part.bind_rotation});
        }
        return targets;
    }

    std::size_t index_of(const physics::ragdoll_definition& definition, const char* joint_name)
    {
        for (std::size_t i = 0; i < definition.parts.size(); ++i)
        {
            if (definition.parts[i].joint_name == joint_name)
            {
                return i;
            }
        }
        FAIL("no part on " << joint_name);
        return 0;
    }

    // The world point of a part's constraint anchor on its own body and on its parent's.
    std::pair<math::vec3, math::vec3> anchors(const physics::ragdoll_state& state, std::size_t part)
    {
        const physics::ragdoll_part_definition& definition = state.definition->parts[part];
        const physics::ragdoll_part_pose& own = state.current[part];
        const physics::ragdoll_part_pose& held = state.current[static_cast<std::size_t>(definition.parent)];
        return {own.position + own.rotation * definition.anchor,
                held.position + held.rotation * definition.parent_anchor};
    }

    struct ragdoll_fixture
    {
        ragdoll_fixture()
        {
            scene.init();
            world.init(&events, jobs);
        }

        ~ragdoll_fixture()
        {
            world.quit();
            scene.quit();
        }

        ragdoll_fixture(const ragdoll_fixture&) = delete;
        ragdoll_fixture& operator=(const ragdoll_fixture&) = delete;

        // A level floor whose top is at z = 0.
        void add_floor()
        {
            runtime::node& floor = scene.create_node(core::string_id{"floor"});
            floor.transform.set_position(math::vec3{0.0f, 0.0f, -0.5f});
            physics::collider_state& shape = colliders.emplace_back();
            shape.settings.fit_to_mesh = false;
            shape.settings.half_extents = math::vec3{40.0f, 40.0f, 0.5f};
            world.attach(floor, shape);
        }

        // A dynamic ball of @p radius at @p center.
        runtime::node& add_ball(const math::vec3& center, float radius)
        {
            runtime::node& ball = scene.create_node(core::string_id{"ball"});
            ball.transform.set_position(center);
            physics::collider_state& shape = colliders.emplace_back();
            shape.settings.fit_to_mesh = false;
            shape.settings.shape = physics::collider_shape::sphere;
            shape.settings.radius = radius;
            world.attach(ball, shape);
            physics::rigidbody_state& body = rigidbodies.emplace_back();
            body.settings.mass = 1.0f;
            world.attach(ball, body);
            return ball;
        }

        // The figure as a ragdoll on a node of its own, its targets the bind pose moved by @p offset, each part
        // named by a node of its joint's name.
        physics::ragdoll_state& add_ragdoll(physics::ragdoll_mode mode, const math::vec3& offset = {})
        {
            runtime::node& owner = scene.create_node(core::string_id{"figure"});
            physics::ragdoll_state& state = ragdolls.emplace_back();
            state.definition = figure();
            state.settings.mode = mode;
            state.targets = bind_targets(*state.definition, offset);
            for (const physics::ragdoll_part_definition& part : state.definition->parts)
            {
                state.part_nodes.push_back(scene.create_node(core::string_id{part.joint_name}, &owner).handle());
            }
            world.attach(owner, state);
            return state;
        }

        void step(double seconds = k_step_seconds)
        {
            const auto count = static_cast<int>(std::lround(seconds / k_step_seconds));
            for (int i = 0; i < count; ++i)
            {
                world.step(k_step_seconds);
            }
        }

        core::event_bus events;
        core::job_pool jobs;
        runtime::scene scene;
        // The component state the world points at; deques keep its addresses stable while it grows.
        std::deque<physics::collider_state> colliders;
        std::deque<physics::rigidbody_state> rigidbodies;
        std::deque<physics::ragdoll_state> ragdolls;
        physics::world world;
    };
} // namespace

TEST_CASE("ragdoll world: a ragdoll is built at its targets once it has one per part, and leaves with its node")
{
    ragdoll_fixture fixture;
    physics::ragdoll_state& state = fixture.add_ragdoll(physics::ragdoll_mode::kinematic, math::vec3{1.0f, 2.0f, 0.0f});
    const std::vector<physics::ragdoll_part_pose> targets = state.targets;
    state.targets.pop_back();
    fixture.step();
    CHECK(fixture.world.ragdoll_count() == 0);
    CHECK_FALSE(state.simulated);

    state.targets = targets;
    fixture.step();
    REQUIRE(fixture.world.ragdoll_count() == 1);
    CHECK(state.simulated);
    REQUIRE(state.current.size() == targets.size());
    for (std::size_t i = 0; i < targets.size(); ++i)
    {
        CAPTURE(i);
        CHECK(math::length(state.current[i].position - targets[i].position) < 1.0e-4f);
        CHECK(math::length(state.previous[i].position - targets[i].position) < 1.0e-4f);
    }

    state.active = false;
    fixture.world.refresh_active(state);
    CHECK(fixture.world.ragdoll_count() == 0);
    CHECK_FALSE(state.simulated);
    state.active = true;
    fixture.world.refresh_active(state);
    fixture.step();
    CHECK(fixture.world.ragdoll_count() == 1);

    fixture.world.detach(state);
    CHECK(fixture.world.ragdoll_count() == 0);
    CHECK(state.attached == nullptr);
}

TEST_CASE("ragdoll world: kinematic parts follow their targets, and simulated ones fall and rest on the floor, held "
          "together by their joints")
{
    ragdoll_fixture fixture;
    fixture.add_floor();
    physics::ragdoll_state& state = fixture.add_ragdoll(physics::ragdoll_mode::kinematic, math::vec3{0.0f, 0.0f, 0.5f});
    fixture.step();
    for (int i = 1; i <= 10; ++i)
    {
        state.targets = bind_targets(*state.definition, math::vec3{0.0f, 0.02f * static_cast<float>(i), 0.5f});
        fixture.step();
    }
    for (std::size_t i = 0; i < state.current.size(); ++i)
    {
        CAPTURE(i);
        CHECK(math::length(state.current[i].position - state.targets[i].position) < 1.0e-3f);
    }

    state.settings.mode = physics::ragdoll_mode::simulated;
    fixture.step(4.0);
    for (std::size_t i = 0; i < state.current.size(); ++i)
    {
        CAPTURE(state.definition->parts[i].joint_name);
        // Down on the floor, none of it through it.
        CHECK(state.current[i].position.z < 0.6f);
        CHECK(state.current[i].position.z > -0.05f);
        if (state.definition->parts[i].parent >= 0)
        {
            const auto [own, held] = anchors(state, i);
            CHECK(math::length(own - held) < 0.03f);
        }
    }
    CHECK(state.speed < 0.2f);
    fixture.step(4.0);
    CHECK(state.sleeping);
}

TEST_CASE("ragdoll world: a ragdoll that goes limp keeps the speed it was moving at")
{
    ragdoll_fixture fixture;
    fixture.world.set_gravity(math::vec3{});
    physics::ragdoll_state& state = fixture.add_ragdoll(physics::ragdoll_mode::kinematic);
    fixture.step();
    // 3 m/s along +X.
    for (int i = 1; i <= 5; ++i)
    {
        state.targets = bind_targets(*state.definition, math::vec3{0.05f * static_cast<float>(i), 0.0f, 0.0f});
        fixture.step();
    }
    state.settings.mode = physics::ragdoll_mode::simulated;
    const float before = state.current[0].position.x;
    fixture.step(0.5);
    CHECK(state.current[0].position.x - before == doctest::Approx(1.5f).epsilon(0.1));
    CHECK(state.speed == doctest::Approx(3.0f).epsilon(0.1));
}

TEST_CASE("ragdoll world: a powered ragdoll holds its pose against gravity, and without torque its arm drops")
{
    const auto arm_drop = [](float torque)
    {
        ragdoll_fixture fixture;
        physics::ragdoll_state& state = fixture.add_ragdoll(physics::ragdoll_mode::powered);
        state.settings.pinned = true;
        state.settings.motor_max_torque = torque;
        fixture.step(2.0);
        const std::size_t arm = index_of(*state.definition, "arm");
        // The arm's far end, 0.4 out along its bone.
        const math::vec3 bone = state.definition->parts[arm].axis * 0.4f;
        const math::vec3 bind_tip =
            state.definition->parts[arm].bind_position + state.definition->parts[arm].bind_rotation * bone;
        const math::vec3 tip = state.current[arm].position + state.current[arm].rotation * bone;
        // The pinned hips stay where their target is.
        CHECK(math::length(state.current[0].position - state.targets[0].position) < 1.0e-3f);
        return bind_tip.z - tip.z;
    };
    CHECK(arm_drop(physics::ragdoll_settings{}.motor_max_torque) < 0.03f);
    CHECK(arm_drop(0.0f) > 0.15f);
}

TEST_CASE("ragdoll world: an impulse without a point pushes the whole ragdoll, and one at a point the part nearest it")
{
    ragdoll_fixture fixture;
    fixture.world.set_gravity(math::vec3{});
    physics::ragdoll_state& state = fixture.add_ragdoll(physics::ragdoll_mode::simulated);
    fixture.step();
    state.impulses.push_back(physics::ragdoll_impulse{math::vec3{30.0f, 0.0f, 0.0f}, {}, false});
    fixture.step();
    const float hips_moved = state.current[0].position.x - state.previous[0].position.x;
    CHECK(hips_moved > 0.0f);
    for (std::size_t i = 0; i < state.current.size(); ++i)
    {
        CAPTURE(state.definition->parts[i].joint_name);
        CHECK(state.current[i].position.x - state.previous[i].position.x == doctest::Approx(hips_moved).epsilon(0.02));
    }
    CHECK(state.impulses.empty());

    // Up at the hand: the arm swings up about its shoulder, its hand rising far faster than the hips.
    const std::size_t arm = index_of(*state.definition, "arm");
    const auto hand_of = [&state, arm](const std::vector<physics::ragdoll_part_pose>& poses)
    { return poses[arm].position + poses[arm].rotation * math::vec3{0.0f, 0.4f, 0.0f}; };
    state.impulses.push_back(physics::ragdoll_impulse{math::vec3{0.0f, 0.0f, 2.0f}, hand_of(state.current), true});
    fixture.step();
    const float hand_rose = hand_of(state.current).z - hand_of(state.previous).z;
    const float hips_rose = state.current[0].position.z - state.previous[0].position.z;
    CHECK(hand_rose > 0.01f);
    CHECK(hand_rose > std::abs(hips_rose) * 4.0f);
}

TEST_CASE("ragdoll world: a kinematic part far from its target is put there, and a teleport puts every part at rest")
{
    ragdoll_fixture fixture;
    physics::ragdoll_state& state = fixture.add_ragdoll(physics::ragdoll_mode::kinematic);
    fixture.step();
    state.targets = bind_targets(*state.definition, math::vec3{6.0f, 0.0f, 0.0f});
    fixture.step();
    CHECK(math::length(state.current[0].position - state.targets[0].position) < 1.0e-4f);
    CHECK(math::length(state.previous[0].position - state.current[0].position) < 1.0e-4f);

    state.settings.mode = physics::ragdoll_mode::simulated;
    fixture.step(0.5);
    state.targets = bind_targets(*state.definition, math::vec3{0.0f, 3.0f, 0.0f});
    state.teleport_requested = true;
    fixture.step();
    CHECK_FALSE(state.teleport_requested);
    // One step of falling from rest at the targets.
    CHECK(math::length(state.current[0].position - state.targets[0].position) < 0.01f);
    CHECK(state.speed < 0.3f);
}

TEST_CASE("ragdoll world: the queries see each part as its node and leave the ragdoll out when told to ignore it")
{
    ragdoll_fixture fixture;
    physics::ragdoll_state& state = fixture.add_ragdoll(physics::ragdoll_mode::kinematic);
    fixture.step();
    const std::size_t head = index_of(*state.definition, "head");
    const std::optional<physics::raycast_hit> hit =
        fixture.world.raycast(math::ray{math::vec3{0.0f, 0.0f, 3.0f}, math::vec3{0.0f, 0.0f, -1.0f}}, 5.0f);
    REQUIRE(hit.has_value());
    CHECK(hit->node == state.part_nodes[head].get());
    CHECK(hit->point.z == doctest::Approx(1.9f).epsilon(0.01));

    const runtime::node* ignored[] = {state.owner};
    CHECK_FALSE(fixture.world
                    .raycast(math::ray{math::vec3{0.0f, 0.0f, 3.0f}, math::vec3{0.0f, 0.0f, -1.0f}},
                             5.0f,
                             false,
                             physics::world::all_layers,
                             ignored)
                    .has_value());

    const std::vector<runtime::node*> touched = fixture.world.overlap_sphere(math::vec3{0.0f, 0.0f, 1.15f}, 0.05f);
    REQUIRE(touched.size() == 1);
    CHECK(touched.front() == state.part_nodes[0].get());

    // A part with no node of its own is its ragdoll's node.
    state.part_nodes[head] = runtime::node_handle{};
    const std::optional<physics::raycast_hit> owner_hit =
        fixture.world.raycast(math::ray{math::vec3{0.0f, 0.0f, 3.0f}, math::vec3{0.0f, 0.0f, -1.0f}}, 5.0f);
    REQUIRE(owner_hit.has_value());
    CHECK(owner_hit->node == state.owner);

    std::vector<math::vec3> positions;
    std::vector<math::vec3> colors;
    fixture.world.debug_lines(positions, colors);
    CHECK_FALSE(positions.empty());
    CHECK(positions.size() == colors.size());
}

TEST_CASE("ragdoll world: a ball that lands on a part reaches the ragdoll's listeners, naming the part's node")
{
    ragdoll_fixture fixture;
    physics::ragdoll_state& state = fixture.add_ragdoll(physics::ragdoll_mode::kinematic);
    runtime::node& ball = fixture.add_ball(math::vec3{0.0f, 0.0f, 2.3f}, 0.1f);
    std::vector<physics::collision_event> heard;
    state.listeners.add_collision([&heard](const physics::collision_event& event) { heard.push_back(event); });
    std::vector<physics::collision_event> ball_heard;
    fixture.rigidbodies.back().listeners.add_collision([&ball_heard](const physics::collision_event& event)
                                                       { ball_heard.push_back(event); });
    fixture.step(1.0);

    const runtime::node* head = state.part_nodes[index_of(*state.definition, "head")].get();
    REQUIRE_FALSE(heard.empty());
    CHECK(heard.front().phase == physics::contact_phase::enter);
    CHECK(heard.front().self == head);
    CHECK(heard.front().other == &ball);
    REQUIRE_FALSE(ball_heard.empty());
    CHECK(ball_heard.front().self == &ball);
    CHECK(ball_heard.front().other == head);
}
