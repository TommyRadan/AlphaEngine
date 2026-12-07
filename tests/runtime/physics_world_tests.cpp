// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <optional>
#include <vector>

#include <core/event_engine.hpp>
#include <core/job_pool.hpp>
#include <core/math/quat.hpp>
#include <core/math/ray.hpp>
#include <core/math/vec3.hpp>
#include <core/memory_tracking.hpp>
#include <rendering_engine/debug_draw/debug_draw.hpp>
#include <rendering_engine/debug_draw/draw_list.hpp>
#include <rendering_engine/render_world.hpp>
#include <runtime/node.hpp>
#include <runtime/physics/physics_body.hpp>
#include <runtime/physics/physics_debug_draw.hpp>
#include <runtime/physics/physics_world.hpp>
#include <runtime/scene.hpp>
#include <tests/runtime/physics_fixture.hpp>

// A physics world is built here without the engine: it is brought up against the test's own event bus, and the
// bodies are registered through the world's attach calls with the heap state a rigidbody or collider component
// would own (the components themselves reach the engine).

namespace
{
    constexpr std::size_t k_box_count = 24;
    constexpr double k_step_seconds = 1.0 / 64.0;

    // A ground and a loose pile of boxes dropped onto it, so the bodies collide and the solver order matters.
    struct physics_fixture
    {
        // When @p reverse_nodes is set the nodes are created in the opposite order to the one the bodies are
        // registered in, so the body records' node addresses run the other way.
        explicit physics_fixture(bool reverse_nodes)
        {
            scene.init();
            std::vector<runtime::node*> created;
            for (std::size_t i = 0; i < k_box_count + 1; ++i)
            {
                created.push_back(&scene.create_node());
            }
            for (std::size_t i = 0; i < created.size(); ++i)
            {
                nodes.push_back(reverse_nodes ? created[created.size() - 1 - i] : created[i]);
            }

            world.init(&events, jobs);

            runtime::node& ground = *nodes[0];
            ground.transform.set_position(core::math::vec3{0.0f, 0.0f, -0.5f});
            runtime::physics::collider_state& ground_shape = colliders.emplace_back();
            ground_shape.settings.half_extents = core::math::vec3{20.0f, 20.0f, 0.5f};
            world.attach(ground, ground_shape);

            for (std::size_t i = 0; i < k_box_count; ++i)
            {
                runtime::node& box = *nodes[i + 1];
                const auto column = static_cast<float>(i % 4);
                const auto row =
                    static_cast<float>(i / 4); // NOLINT(bugprone-integer-division): the grid row is the whole quotient
                box.transform.set_position(
                    core::math::vec3{column * 0.7f + row * 0.13f, row * 0.11f - column * 0.05f, 1.0f + row * 1.1f});
                box.transform.set_rotation(core::math::vec3{0.1f * row, 0.2f * column, 0.05f * (row + column)});
                runtime::physics::rigidbody_state& body = rigidbodies.emplace_back();
                body.settings.type = runtime::physics::body_type::dynamic_body;
                world.attach(box, body);
                world.attach(box, colliders.emplace_back());
            }
        }

        ~physics_fixture()
        {
            world.quit();
            scene.quit();
        }

        physics_fixture(const physics_fixture&) = delete;
        physics_fixture& operator=(const physics_fixture&) = delete;

        void step(int count)
        {
            for (int i = 0; i < count; ++i)
            {
                world.step(k_step_seconds);
            }
            world.interpolate(1.0f);
        }

        std::vector<std::optional<std::uint32_t>> body_ids() const
        {
            std::vector<std::optional<std::uint32_t>> ids;
            ids.reserve(nodes.size());
            for (const runtime::node* owner : nodes)
            {
                ids.push_back(world.body_id(*owner));
            }
            return ids;
        }

        std::vector<core::math::vec3> positions() const
        {
            std::vector<core::math::vec3> result;
            result.reserve(nodes.size());
            for (const runtime::node* owner : nodes)
            {
                result.push_back(owner->transform.get_position());
            }
            return result;
        }

        core::event_bus events;
        core::job_pool jobs;
        runtime::scene scene;
        // The component state the world points at; deques keep its addresses stable while it grows.
        std::deque<runtime::physics::rigidbody_state> rigidbodies;
        std::deque<runtime::physics::collider_state> colliders;
        // Indexed by registration order: the ground first, then the boxes.
        std::vector<runtime::node*> nodes;
        runtime::physics::world world;
    };
} // namespace

TEST_CASE("physics: bodies get ids in the order their nodes were registered")
{
    physics_fixture fixture{true};
    fixture.step(1);

    const std::vector<std::optional<std::uint32_t>> ids = fixture.body_ids();
    REQUIRE(fixture.world.body_count() == k_box_count + 1);
    for (std::size_t i = 0; i < ids.size(); ++i)
    {
        REQUIRE(ids[i].has_value());
        if (i > 0)
        {
            CHECK(*ids[i - 1] < *ids[i]);
        }
    }
}

TEST_CASE("physics: two worlds built from the same scene step to the same ids and positions")
{
    physics_fixture forward{false};
    physics_fixture reversed{true};
    forward.step(120);
    reversed.step(120);

    CHECK(forward.body_ids() == reversed.body_ids());
    const std::vector<core::math::vec3> expected = forward.positions();
    const std::vector<core::math::vec3> actual = reversed.positions();
    REQUIRE(expected.size() == actual.size());
    for (std::size_t i = 0; i < expected.size(); ++i)
    {
        CHECK(expected[i].x == actual[i].x);
        CHECK(expected[i].y == actual[i].y);
        CHECK(expected[i].z == actual[i].z);
    }
    // The pile fell onto the ground rather than staying where it was placed.
    CHECK(expected[k_box_count].z < 1.0f + 5.0f * 1.1f - 1.0f);
}

TEST_CASE("physics: a body removed between steps leaves the other bodies in their order")
{
    physics_fixture fixture{true};
    fixture.step(1);
    const std::vector<std::optional<std::uint32_t>> before = fixture.body_ids();

    fixture.world.detach(fixture.rigidbodies[3]);
    fixture.world.detach(fixture.colliders[4]);
    fixture.step(1);
    CHECK_FALSE(fixture.world.body_id(*fixture.nodes[4]).has_value());
    CHECK(fixture.world.body_count() == k_box_count);

    fixture.world.attach(*fixture.nodes[4], fixture.rigidbodies[3]);
    fixture.world.attach(*fixture.nodes[4], fixture.colliders[4]);
    fixture.step(1);
    const std::vector<std::optional<std::uint32_t>> after = fixture.body_ids();
    for (std::size_t i = 0; i < before.size(); ++i)
    {
        if (i != 4)
        {
            CHECK(after[i] == before[i]);
        }
    }
    REQUIRE(after[4].has_value());
    CHECK(fixture.world.body_count() == k_box_count + 1);
}

TEST_CASE("physics: the debug wireframe records every collider line on top, for one frame, in tools builds")
{
    physics_fixture fixture{false};
    fixture.step(30);

    std::vector<core::math::vec3> positions;
    std::vector<core::math::vec3> colors;
    fixture.world.debug_lines(positions, colors);
    REQUIRE(!positions.empty());
    REQUIRE(positions.size() % 2 == 0);

    rendering_engine::render_world target;
    runtime::physics::draw_debug(fixture.world, target);
    const rendering_engine::debug_draw::draw_list& list = target.debug_draw_list();
    CHECK(list.lines(true).empty());
    if constexpr (rendering_engine::debug_draw::enabled)
    {
        REQUIRE(list.lines(false).size() == positions.size() / 2);
        for (std::size_t i = 0; i < list.lines(false).size(); ++i)
        {
            const rendering_engine::debug_draw::line_segment& line = list.lines(false)[i];
            CHECK(line.from == positions[i * 2]);
            CHECK(line.to == positions[i * 2 + 1]);
            CHECK(line.color == colors[i * 2]);
        }
        // Drawn for the one frame: the next tick drops it.
        target.debug_draw_list().advance(0.0f);
        CHECK(target.debug_draw_list().lines(false).empty());
    }
    else
    {
        CHECK(list.lines(false).empty());
    }
}

#if defined(__linux__)
namespace
{
    // The threads of this process, as the kernel lists them.
    std::size_t thread_count()
    {
        std::size_t count = 0;
        for ([[maybe_unused]] const auto& entry : std::filesystem::directory_iterator{"/proc/self/task"})
        {
            ++count;
        }
        return count;
    }
} // namespace

TEST_CASE("physics: a world steps on the job pool it is given and starts no threads of its own")
{
    core::event_bus events;
    core::job_pool jobs;
    runtime::scene scene;
    scene.init();
    // A thread an earlier test started may still be ending, so the count
    // can fall while the world steps; a world that started a thread of its
    // own would make it rise above the count taken here.
    const std::size_t before = thread_count();

    {
        runtime::physics::world world;
        world.init(&events, jobs);
        std::deque<runtime::physics::rigidbody_state> bodies;
        std::deque<runtime::physics::collider_state> shapes;
        for (int i = 0; i < 64; ++i)
        {
            runtime::node& box = scene.create_node();
            box.transform.set_position(core::math::vec3{static_cast<float>(i % 8), static_cast<float>(i / 8), 1.0f});
            world.attach(box, bodies.emplace_back());
            world.attach(box, shapes.emplace_back());
        }
        for (int step = 0; step < 30; ++step)
        {
            world.step(k_step_seconds);
            CHECK(thread_count() <= before);
        }
        world.quit();
    }

    CHECK(thread_count() <= before);
    scene.quit();
}
#endif

TEST_CASE("physics: raycasts and overlap queries see only the bodies on the layers their mask names")
{
    core::event_bus events;
    core::job_pool jobs;
    runtime::scene scene;
    scene.init();
    std::deque<runtime::physics::collider_state> colliders;
    runtime::physics::world world;
    world.init(&events, jobs);

    // Three unit boxes along +x, on layers 0, 1 and 2; the last is a trigger.
    std::vector<runtime::node*> boxes;
    for (std::uint32_t index = 0; index < 3; ++index)
    {
        runtime::node& box = scene.create_node();
        box.transform.set_position(core::math::vec3{3.0f * static_cast<float>(index), 0.0f, 0.0f});
        runtime::physics::collider_state& shape = colliders.emplace_back();
        shape.settings.layer = index;
        shape.settings.is_trigger = index == 2;
        world.attach(box, shape);
        boxes.push_back(&box);
    }
    world.step(k_step_seconds);

    const core::math::ray along_x{core::math::vec3{-5.0f, 0.0f, 0.0f}, core::math::vec3{1.0f, 0.0f, 0.0f}};
    const std::optional<runtime::physics::raycast_hit> first = world.raycast(along_x, 20.0f);
    REQUIRE(first.has_value());
    CHECK(first->node == boxes[0]);
    CHECK(first->distance == doctest::Approx(4.5f));
    const std::optional<runtime::physics::raycast_hit> second = world.raycast(along_x, 20.0f, false, 1u << 1);
    REQUIRE(second.has_value());
    CHECK(second->node == boxes[1]);
    CHECK_FALSE(world.raycast(along_x, 20.0f, false, 1u << 2).has_value());
    const std::optional<runtime::physics::raycast_hit> trigger = world.raycast(along_x, 20.0f, true, 1u << 2);
    REQUIRE(trigger.has_value());
    CHECK(trigger->node == boxes[2]);
    CHECK(trigger->trigger);

    CHECK(world.overlap_sphere(core::math::vec3{3.0f, 0.0f, 0.0f}, 1.0f) == std::vector<runtime::node*>{boxes[1]});
    CHECK(world.overlap_sphere(core::math::vec3{3.0f, 0.0f, 0.0f}, 1.0f, false, 1u << 0).empty());
    const core::math::vec3 everything{10.0f, 2.0f, 2.0f};
    CHECK(world.overlap_box(core::math::vec3{3.0f, 0.0f, 0.0f}, everything, core::math::quat{}) ==
          std::vector<runtime::node*>{boxes[0], boxes[1]});
    CHECK(world.overlap_box(core::math::vec3{3.0f, 0.0f, 0.0f}, everything, core::math::quat{}, true) ==
          std::vector<runtime::node*>{boxes[0], boxes[1], boxes[2]});
    CHECK(world.overlap_box(core::math::vec3{3.0f, 0.0f, 0.0f}, everything, core::math::quat{}, true, 0b101) ==
          std::vector<runtime::node*>{boxes[0], boxes[2]});

    world.quit();
    scene.quit();
}

TEST_CASE("physics: what Jolt allocates is charged to the physics tag and returned when the world goes")
{
    core::event_bus events;
    core::job_pool jobs;
    const std::int64_t before = core::memory::stats(core::memory::tag::physics).bytes;
    {
        runtime::physics::world world;
        world.init(&events, jobs);
        CHECK(core::memory::stats(core::memory::tag::physics).bytes > before);
        world.quit();
    }
    CHECK(core::memory::stats(core::memory::tag::physics).bytes == before);
}

TEST_CASE("physics: a free body spins the way its angular velocity says")
{
    core::event_bus events;
    core::job_pool jobs;
    runtime::scene scene;
    scene.init();
    runtime::physics::world world;
    world.init(&events, jobs);
    world.set_gravity(core::math::vec3{});

    // A box given each spin in turn from rest, unturned: 16 steps of 1/64 s at the angular velocity turn it by
    // a quarter of the velocity's magnitude in radians, about the velocity's axis, in its direction.
    struct spin_case
    {
        core::math::vec3 angular_velocity;
        core::math::vec3 axis;
        float radians_per_second;
    };
    const std::vector<spin_case> spins{
        {core::math::vec3{0.0f, 0.0f, -3.0f}, core::math::vec3{0.0f, 0.0f, 1.0f}, -3.0f},
        {core::math::vec3{0.0f, 0.0f, 2.0f}, core::math::vec3{0.0f, 0.0f, 1.0f}, 2.0f},
        {core::math::vec3{1.5f, 0.0f, 0.0f}, core::math::vec3{1.0f, 0.0f, 0.0f}, 1.5f},
        {core::math::vec3{0.0f, -2.5f, 0.0f}, core::math::vec3{0.0f, 1.0f, 0.0f}, -2.5f},
    };
    std::deque<runtime::physics::rigidbody_state> rigidbodies;
    std::deque<runtime::physics::collider_state> colliders;
    for (const spin_case& spin : spins)
    {
        runtime::node& box = scene.create_node();
        box.transform.set_position(core::math::vec3{0.0f, 0.0f, 5.0f});
        runtime::physics::collider_state& shape = colliders.emplace_back();
        shape.settings.fit_to_mesh = false;
        shape.settings.half_extents = core::math::vec3{0.5f, 0.2f, 0.1f};
        runtime::physics::rigidbody_state& body = rigidbodies.emplace_back();
        body.settings.linear_damping = 0.0f;
        body.settings.angular_damping = 0.0f;
        body.angular_velocity = spin.angular_velocity;
        body.velocity_dirty = true;
        world.attach(box, shape);
        world.attach(box, body);

        constexpr int k_steps = 16;
        for (int i = 0; i < k_steps; ++i)
        {
            world.step(k_step_seconds);
        }
        world.interpolate(1.0f);

        const float angle = spin.radians_per_second * static_cast<float>(k_steps * k_step_seconds);
        // q and -q are the same rotation; take the one with w >= 0.
        core::math::quat turned = box.transform.get_quaternion();
        if (turned.w < 0.0f)
        {
            turned = core::math::quat{-turned.w, -turned.x, -turned.y, -turned.z};
        }
        const core::math::vec3 turned_axis{turned.x, turned.y, turned.z};
        // The rotation's axis part points along the spin axis times sin(angle / 2): its sign is the spin's.
        CHECK(core::math::dot(turned_axis, spin.axis) * angle > 0.0f);
        CHECK(core::math::dot(turned_axis, spin.axis) == doctest::Approx(std::sin(0.5f * angle)).epsilon(0.01));
        CHECK(turned.w == doctest::Approx(std::cos(0.5f * angle)).epsilon(0.01));

        world.detach(body);
        world.detach(shape);
        scene.destroy_node(box);
        scene.apply_deferred();
    }

    world.quit();
    scene.quit();
}

TEST_CASE("physics: a dynamic body reports where the last step left it, which its node trails")
{
    core::event_bus events;
    core::job_pool jobs;
    runtime::scene scene;
    scene.init();
    runtime::physics::world world;
    world.init(&events, jobs);

    // A box whose shape sits off its node's origin, so its centre of mass does too.
    runtime::node& box = scene.create_node();
    box.transform.set_position(core::math::vec3{0.0f, 0.0f, 10.0f});
    runtime::physics::collider_state shape;
    shape.settings.fit_to_mesh = false;
    shape.settings.center = core::math::vec3{1.0f, 0.0f, 0.0f};
    runtime::physics::rigidbody_state body;
    world.attach(box, shape);
    world.attach(box, body);
    CHECK_FALSE(body.pose.has_value());
    world.step(k_step_seconds);
    world.step(k_step_seconds);
    REQUIRE(body.pose.has_value());
    CHECK(body.pose->position.z < 10.0f);
    CHECK(body.pose->center_of_mass.x == doctest::Approx(1.0f));
    CHECK(body.pose->center_of_mass.z == doctest::Approx(body.pose->position.z));

    // Halfway between the last two steps, the falling node is above where the body is.
    world.interpolate(0.5f);
    CHECK(box.transform.get_position().z > body.pose->position.z);
    world.interpolate(1.0f);
    CHECK(box.transform.get_position().z == doctest::Approx(body.pose->position.z));

    // Moved by game code, the body is placed there at the next step, which reports it from there.
    box.transform.set_position(core::math::vec3{5.0f, 0.0f, 10.0f});
    world.step(k_step_seconds);
    REQUIRE(body.pose.has_value());
    CHECK(body.pose->position.x == doctest::Approx(5.0f));

    world.detach(body);
    world.detach(shape);
    world.quit();
    scene.quit();
}

TEST_CASE("physics: a force that does not wake a body lets it fall asleep under it, and is dropped while it sleeps")
{
    tests::physics_fixture fixture;
    fixture.add_floor();
    // Two cubes resting on the floor, each held up by half its weight every step: one by a force that wakes it, the
    // other by one that does not.
    const core::math::vec3 woken_at{-2.0f, 0.0f, 0.5f};
    const core::math::vec3 held_at{2.0f, 0.0f, 0.5f};
    runtime::physics::rigidbody_state& woken = fixture.add_cube(woken_at);
    runtime::physics::rigidbody_state& held = fixture.add_cube(held_at);
    const core::math::vec3 half_weight = fixture.world.gravity() * (-0.5f * held.settings.mass);
    for (int i = 0; i < 256; ++i)
    {
        woken.forces_at.push_back({half_weight, woken_at, true});
        held.forces_at.push_back({half_weight, held_at, false});
        fixture.world.step(tests::physics_fixture::step_seconds);
    }
    CHECK_FALSE(woken.sleeping);
    CHECK(held.sleeping);

    // Asleep, it is left asleep by such a force, however strong.
    for (int i = 0; i < 8; ++i)
    {
        held.forces_at.push_back({half_weight * 4.0f, held_at, false});
        fixture.world.step(tests::physics_fixture::step_seconds);
    }
    CHECK(held.sleeping);

    // Woken for the same step, it is pushed by it.
    held.forces_at.push_back({half_weight * 4.0f, held_at, false});
    held.wake_requested = true;
    fixture.world.step(tests::physics_fixture::step_seconds);
    CHECK_FALSE(held.sleeping);
    CHECK(held.linear_velocity.z > 0.0f);
}
