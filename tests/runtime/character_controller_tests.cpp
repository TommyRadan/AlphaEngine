// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cmath>
#include <deque>
#include <optional>

#include <core/event_engine.hpp>
#include <core/job_pool.hpp>
#include <core/math/constants.hpp>
#include <core/math/ray.hpp>
#include <core/math/vec3.hpp>
#include <runtime/node.hpp>
#include <runtime/physics/physics_body.hpp>
#include <runtime/physics/physics_world.hpp>
#include <runtime/scene.hpp>

// The characters are registered through the world's attach calls with the heap state a
// character_controller_component would own, as physics_world_tests.cpp does for bodies, so the world runs without
// the engine.

namespace
{
    namespace math = core::math;
    namespace physics = runtime::physics;

    constexpr double k_step_seconds = 1.0 / 60.0;

    struct character_fixture
    {
        character_fixture()
        {
            scene.init();
            world.init(&events, jobs);
        }

        ~character_fixture()
        {
            world.quit();
            scene.quit();
        }

        character_fixture(const character_fixture&) = delete;
        character_fixture& operator=(const character_fixture&) = delete;

        // A static box of @p half_extents centred at @p center, turned by the euler angles @p rotation (radians).
        runtime::node&
        add_box(const math::vec3& center, const math::vec3& half_extents, const math::vec3& rotation = {})
        {
            runtime::node& box = scene.create_node();
            box.transform.set_position(center);
            box.transform.set_rotation(rotation);
            physics::collider_state& shape = colliders.emplace_back();
            shape.settings.fit_to_mesh = false;
            shape.settings.half_extents = half_extents;
            world.attach(box, shape);
            return box;
        }

        // A level floor whose top is at z = 0.
        runtime::node& add_floor()
        {
            return add_box(math::vec3{0.0f, 0.0f, -0.5f}, math::vec3{30.0f, 30.0f, 0.5f});
        }

        // A box of @p half_extents at @p center that a rigidbody of @p type and @p mass moves.
        runtime::node&
        add_body(const math::vec3& center, const math::vec3& half_extents, physics::body_type type, float mass = 10.0f)
        {
            runtime::node& box = add_box(center, half_extents);
            physics::rigidbody_state& body = rigidbodies.emplace_back();
            body.settings.type = type;
            body.settings.mass = mass;
            world.attach(box, body);
            return box;
        }

        // A character standing with its feet at @p feet.
        physics::character_state& add_character(const math::vec3& feet,
                                                const physics::character_settings& settings = {})
        {
            runtime::node& owner = scene.create_node();
            owner.transform.set_position(feet);
            physics::character_state& state = characters.emplace_back();
            state.settings = settings;
            world.attach(owner, state);
            return state;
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

        // Steps for @p seconds, moving @p mover by @p velocity before every step, as game code drives a
        // kinematic body through its node.
        void step_moving(double seconds, runtime::node& mover, const math::vec3& velocity)
        {
            const auto count = static_cast<int>(std::lround(seconds / k_step_seconds));
            for (int i = 0; i < count; ++i)
            {
                mover.transform.set_position(mover.transform.get_position() +
                                             velocity * static_cast<float>(k_step_seconds));
                world.step(k_step_seconds);
            }
            world.interpolate(1.0f);
        }

        static math::vec3 feet(const physics::character_state& state)
        {
            return state.owner->transform.get_position();
        }

        core::event_bus events;
        core::job_pool jobs;
        runtime::scene scene;
        // The component state the world points at; deques keep its addresses stable while it grows.
        std::deque<physics::collider_state> colliders;
        std::deque<physics::rigidbody_state> rigidbodies;
        std::deque<physics::character_state> characters;
        physics::world world;
    };
} // namespace

TEST_CASE("character controller: a character falls onto the ground and stands on it")
{
    character_fixture fixture;
    runtime::node& floor = fixture.add_floor();
    physics::character_state& character = fixture.add_character(math::vec3{0.0f, 0.0f, 1.0f});

    fixture.step(k_step_seconds);
    CHECK(fixture.world.character_count() == 1);
    CHECK(character.ground == physics::ground_state::in_air);
    CHECK(character.ground_node.get() == nullptr);

    fixture.step(1.5);
    CHECK(character.ground == physics::ground_state::on_ground);
    CHECK(character.ground_node.get() == &floor);
    CHECK(character.ground_normal.z == doctest::Approx(1.0f).epsilon(0.01));
    CHECK(character_fixture::feet(character).z == doctest::Approx(0.0f).epsilon(0.05));
    // Held on the ground, it reads no speed into it.
    CHECK(math::length(character.velocity) < 0.001f);
}

TEST_CASE("character controller: a character jumps only from the ground")
{
    character_fixture fixture;
    fixture.add_floor();
    physics::character_state& character = fixture.add_character(math::vec3{0.0f, 0.0f, 0.0f});
    fixture.step(0.5);
    REQUIRE(character.ground == physics::ground_state::on_ground);

    character.jump_speed = 5.0f;
    character.jump_requested = true;
    fixture.step(0.25);
    CHECK(character.ground == physics::ground_state::in_air);
    const float height = character_fixture::feet(character).z;
    CHECK(height > 0.5f);

    // A jump asked for in the air is dropped.
    character.jump_requested = true;
    fixture.step(k_step_seconds);
    CHECK(character_fixture::feet(character).z < height + 0.2f);
    CHECK_FALSE(character.jump_requested);

    fixture.step(2.0);
    CHECK(character.ground == physics::ground_state::on_ground);
    CHECK(character_fixture::feet(character).z == doctest::Approx(0.0f).epsilon(0.05));
}

TEST_CASE("character controller: a character walks up a step no higher than its step height")
{
    // A step 0.25 high whose edge is at x = 1.
    for (const float step_height : {0.35f, 0.0f})
    {
        CAPTURE(step_height);
        character_fixture fixture;
        fixture.add_floor();
        runtime::node& stair = fixture.add_box(math::vec3{3.0f, 0.0f, 0.125f}, math::vec3{2.0f, 2.0f, 0.125f});
        physics::character_settings settings;
        settings.step_height = step_height;
        physics::character_state& character = fixture.add_character(math::vec3{0.0f, 0.0f, 0.0f}, settings);
        fixture.step(0.25);

        character.move_velocity = math::vec3{2.0f, 0.0f, 0.0f};
        fixture.step(2.0);
        const math::vec3 feet = character_fixture::feet(character);
        if (step_height > 0.0f)
        {
            CHECK(feet.x > 2.0f);
            CHECK(feet.z == doctest::Approx(0.25f).epsilon(0.05));
            CHECK(character.ground == physics::ground_state::on_ground);
            CHECK(character.ground_node.get() == &stair);
        }
        else
        {
            // Held at the step's edge by its radius.
            CHECK(feet.x < 1.0f);
            CHECK(feet.x > 0.5f);
            CHECK(feet.z == doctest::Approx(0.0f).epsilon(0.05));
        }
    }
}

TEST_CASE("character controller: a character walks up a slope no steeper than its slope limit")
{
    // A ramp rising along +X from x = 1 at the given angle; the limit is 45 degrees.
    for (const float degrees : {30.0f, 60.0f})
    {
        CAPTURE(degrees);
        character_fixture fixture;
        fixture.add_floor();
        const float angle = degrees * math::pi / 180.0f;
        const math::vec3 half_extents{4.0f, 2.0f, 0.5f};
        // The ramp's lower top edge, (-4, 0, 0.5) in the box, goes to (1, 0, 0).
        const math::vec3 edge{-half_extents.x * std::cos(angle) - half_extents.z * std::sin(angle),
                              0.0f,
                              -half_extents.x * std::sin(angle) + half_extents.z * std::cos(angle)};
        fixture.add_box(math::vec3{1.0f, 0.0f, 0.0f} - edge, half_extents, math::vec3{0.0f, -angle, 0.0f});
        physics::character_state& character = fixture.add_character(math::vec3{0.0f, 0.0f, 0.0f});
        fixture.step(0.25);

        character.move_velocity = math::vec3{2.0f, 0.0f, 0.0f};
        fixture.step(2.0);
        const math::vec3 feet = character_fixture::feet(character);
        if (degrees < 45.0f)
        {
            // Two metres along a 30 degree ramp rises a metre.
            CHECK(feet.z > 0.8f);
            CHECK(feet.z == doctest::Approx((feet.x - 1.0f) * std::tan(angle)).epsilon(0.1));
            CHECK(character.ground == physics::ground_state::on_ground);

            // Standing still on it, the character does not slide down.
            character.move_velocity = math::vec3{};
            fixture.step(0.25);
            const math::vec3 standing = character_fixture::feet(character);
            fixture.step(1.0);
            CHECK(math::length(character_fixture::feet(character) - standing) < 0.01f);
        }
        else
        {
            CHECK(feet.z < 0.4f);
            CHECK(feet.x < 1.2f);
        }
    }
}

TEST_CASE("character controller: a character rides a moving platform")
{
    character_fixture fixture;
    // A platform with its top at z = 0.5, carried along +X at 1.5 m/s.
    runtime::node& platform = fixture.add_body(
        math::vec3{0.0f, 0.0f, 0.25f}, math::vec3{2.0f, 2.0f, 0.25f}, physics::body_type::kinematic_body);
    physics::character_state& character = fixture.add_character(math::vec3{0.0f, 0.0f, 0.5f});
    fixture.step(0.25);
    REQUIRE(character.ground == physics::ground_state::on_ground);

    const math::vec3 start = character_fixture::feet(character);
    const math::vec3 velocity{1.5f, 0.0f, 0.0f};
    fixture.step_moving(1.0, platform, velocity);
    const math::vec3 travelled = character_fixture::feet(character) - start;
    CHECK(travelled.x == doctest::Approx(1.5f).epsilon(0.05));
    CHECK(std::fabs(travelled.y) < 0.02f);
    CHECK(character_fixture::feet(character).z == doctest::Approx(0.5f).epsilon(0.05));
    CHECK(character.ground == physics::ground_state::on_ground);
    CHECK(character.ground_node.get() == &platform);
    CHECK(character.ground_velocity.x == doctest::Approx(1.5f).epsilon(0.05));

    // Drawn at any point between the last two steps, it stands where it does on the platform, whose node game code
    // placed at the latest step: no sliding to and fro between steps.
    const float offset = character_fixture::feet(character).x - static_cast<float>(platform.transform.get_position().x);
    for (const float alpha : {0.0f, 0.25f, 0.5f, 0.75f, 1.0f})
    {
        CAPTURE(alpha);
        fixture.world.interpolate(alpha);
        CHECK(character_fixture::feet(character).x - platform.transform.get_position().x ==
              doctest::Approx(offset).epsilon(0.0001));
    }
}

TEST_CASE("character controller: a character walking on a moving platform is drawn moving smoothly on it")
{
    character_fixture fixture;
    runtime::node& platform = fixture.add_body(
        math::vec3{0.0f, 0.0f, 0.25f}, math::vec3{4.0f, 4.0f, 0.25f}, physics::body_type::kinematic_body);
    physics::character_state& character = fixture.add_character(math::vec3{-2.0f, 0.0f, 0.5f});
    fixture.step(0.25);
    character.move_velocity = math::vec3{0.0f, 1.0f, 0.0f};
    fixture.step_moving(0.5, platform, math::vec3{3.0f, 0.0f, 0.0f});

    // Across the platform it walks a step's worth from the previous step's position to the latest one, while along
    // it, the way the platform moves, it keeps its place on the platform.
    fixture.world.interpolate(0.0f);
    const math::vec3 start = character_fixture::feet(character) - platform.transform.get_position();
    fixture.world.interpolate(1.0f);
    const math::vec3 end = character_fixture::feet(character) - platform.transform.get_position();
    CHECK(end.x == doctest::Approx(start.x).epsilon(0.0001));
    CHECK(end.y - start.y == doctest::Approx(1.0f * static_cast<float>(k_step_seconds)).epsilon(0.05));
}

TEST_CASE("character controller: a character pushes dynamic bodies and is pushed by moving bodies")
{
    SUBCASE("it pushes a box it walks into")
    {
        // A 2 kg box, which the floor's friction holds with about 10 N, and a character that pushes with up to
        // 200 N: a margin wide enough that the push does not hang on how the contact falls between steps.
        character_fixture fixture;
        fixture.add_floor();
        runtime::node& box = fixture.add_body(
            math::vec3{1.5f, 0.0f, 0.3f}, math::vec3{0.3f, 0.3f, 0.3f}, physics::body_type::dynamic_body, 2.0f);
        physics::character_settings settings;
        settings.push_strength = 200.0f;
        physics::character_state& character = fixture.add_character(math::vec3{0.0f, 0.0f, 0.0f}, settings);
        fixture.step(0.25);
        const auto box_start = static_cast<float>(box.transform.get_position().x);

        // Walk until the box starts to move, then on for a second: the box goes on ahead of the character.
        character.move_velocity = math::vec3{2.0f, 0.0f, 0.0f};
        int steps = 0;
        while (box.transform.get_position().x < box_start + 0.01f && steps < 120)
        {
            fixture.step(k_step_seconds);
            ++steps;
        }
        REQUIRE(steps < 120);
        const auto box_moving = static_cast<float>(box.transform.get_position().x);
        fixture.step(1.0);
        CHECK(box.transform.get_position().x > box_moving + 1.0f);
        CHECK(box.transform.get_position().x > character_fixture::feet(character).x);
    }

    SUBCASE("a moving wall pushes it")
    {
        character_fixture fixture;
        fixture.add_floor();
        runtime::node& wall = fixture.add_body(
            math::vec3{1.5f, 0.0f, 1.0f}, math::vec3{0.25f, 2.0f, 1.0f}, physics::body_type::kinematic_body);
        physics::character_state& character = fixture.add_character(math::vec3{0.0f, 0.0f, 0.0f});
        fixture.step(0.25);

        fixture.step_moving(1.5, wall, math::vec3{-1.5f, 0.0f, 0.0f});
        // The wall's near face ends up at x = -1, and the character's axis a radius in front of it.
        CHECK(character_fixture::feet(character).x == doctest::Approx(-1.3f).epsilon(0.05));
    }
}

TEST_CASE("character controller: moving the node teleports the character, and a disabled one leaves the world")
{
    character_fixture fixture;
    fixture.add_floor();
    physics::character_state& character = fixture.add_character(math::vec3{0.0f, 0.0f, 0.0f});
    fixture.step(0.25);

    character.owner->transform.set_position(math::vec3{5.0f, -3.0f, 0.0f});
    fixture.step(k_step_seconds);
    const math::vec3 feet = character_fixture::feet(character);
    CHECK(feet.x == doctest::Approx(5.0f));
    CHECK(feet.y == doctest::Approx(-3.0f));

    // As the component does from on_active_changed: out of the world and its queries at once, with no step.
    const math::ray down{math::vec3{5.0f, -3.0f, 5.0f}, math::vec3{0.0f, 0.0f, -1.0f}};
    REQUIRE(fixture.world.raycast(down, 10.0f)->node == character.owner);
    character.active = false;
    fixture.world.refresh_active(character);
    CHECK(fixture.world.character_count() == 0);
    CHECK(fixture.world.raycast(down, 10.0f)->node != character.owner);
    character.owner->transform.set_position(math::vec3{-5.0f, 3.0f, 0.0f});
    fixture.world.interpolate(0.5f);
    CHECK(character_fixture::feet(character).x == doctest::Approx(-5.0f));

    character.active = true;
    fixture.world.refresh_active(character);
    CHECK(fixture.world.character_count() == 1);
    const math::ray down_again{math::vec3{-5.0f, 3.0f, 5.0f}, math::vec3{0.0f, 0.0f, -1.0f}};
    CHECK(fixture.world.raycast(down_again, 10.0f)->node == character.owner);

    fixture.world.detach(character);
    CHECK(character.attached == nullptr);
    fixture.step(k_step_seconds);
    CHECK(fixture.world.character_count() == 0);
}

TEST_CASE("character controller: the queries see a character as its node, on its layer")
{
    character_fixture fixture;
    runtime::node& floor = fixture.add_floor();
    physics::character_settings settings;
    settings.layer = 3;
    physics::character_state& character = fixture.add_character(math::vec3{0.0f, 0.0f, 0.0f}, settings);
    fixture.step(0.25);

    const math::ray down{math::vec3{0.0f, 0.0f, 5.0f}, math::vec3{0.0f, 0.0f, -1.0f}};
    const std::optional<physics::raycast_hit> hit = fixture.world.raycast(down, 10.0f);
    REQUIRE(hit.has_value());
    CHECK(hit->node == character.owner);
    CHECK(hit->point.z == doctest::Approx(1.8f).epsilon(0.05));

    // A mask without the character's layer sees the floor beneath it.
    const std::optional<physics::raycast_hit> past = fixture.world.raycast(down, 10.0f, false, 1u << 0);
    REQUIRE(past.has_value());
    CHECK(past->node == &floor);

    const auto around = fixture.world.overlap_sphere(math::vec3{0.0f, 0.0f, 1.0f}, 0.5f, false, 1u << 3);
    REQUIRE(around.size() == 1);
    CHECK(around.front() == character.owner);
}

TEST_CASE("character controller: a new radius or height reshapes the character where it is, as it moves")
{
    SUBCASE("a falling character keeps falling")
    {
        character_fixture fixture;
        fixture.add_floor();
        physics::character_state& character = fixture.add_character(math::vec3{0.0f, 0.0f, 20.0f});
        fixture.step(1.0);
        REQUIRE(character.ground == physics::ground_state::in_air);
        const float falling = character.velocity.z;
        REQUIRE(falling < -9.0f);

        character.settings.height = 1.2f;
        fixture.step(k_step_seconds);
        CHECK(character.velocity.z < falling);
        CHECK(character.ground == physics::ground_state::in_air);
    }

    SUBCASE("a walking character carries on from where it is")
    {
        // The same walk twice, the second with the radius changed on a frame drawn at the start of a step.
        float ends[2]{};
        for (int changed = 0; changed < 2; ++changed)
        {
            character_fixture fixture;
            fixture.add_floor();
            physics::character_state& character = fixture.add_character(math::vec3{0.0f, 0.0f, 0.0f});
            fixture.step(0.25);
            character.move_velocity = math::vec3{6.0f, 0.0f, 0.0f};
            fixture.step(0.25);
            fixture.world.interpolate(0.0f);
            if (changed == 1)
            {
                character.settings.radius = 0.35f;
            }
            fixture.step(0.25);
            ends[changed] = character_fixture::feet(character).x;
        }
        CHECK(ends[1] == doctest::Approx(ends[0]).epsilon(0.001));
    }

    SUBCASE("a capsule that does not fit waits for room")
    {
        character_fixture fixture;
        fixture.add_floor();
        // A ceiling whose underside is 1.5 m up.
        runtime::node& ceiling = fixture.add_box(math::vec3{0.0f, 0.0f, 1.75f}, math::vec3{3.0f, 3.0f, 0.25f});
        physics::character_settings settings;
        settings.height = 1.2f;
        physics::character_state& character = fixture.add_character(math::vec3{0.0f, 0.0f, 0.0f}, settings);
        fixture.step(0.25);

        // A ray beside the ceiling's underside, through where a 1.8 m capsule's head would be.
        const math::ray across{math::vec3{-2.0f, 0.0f, 1.35f}, math::vec3{1.0f, 0.0f, 0.0f}};
        const auto head_hit = [&]()
        {
            const std::optional<physics::raycast_hit> hit = fixture.world.raycast(across, 4.0f);
            return hit.has_value() && hit->node == character.owner;
        };
        REQUIRE_FALSE(head_hit());

        character.settings.height = 1.8f;
        fixture.step(0.25);
        CHECK_FALSE(head_hit());
        CHECK(character_fixture::feet(character).z == doctest::Approx(0.0f).epsilon(0.05));

        ceiling.transform.set_position(math::vec3{0.0f, 0.0f, 3.0f});
        fixture.step(k_step_seconds * 2);
        CHECK(head_hit());
    }
}
