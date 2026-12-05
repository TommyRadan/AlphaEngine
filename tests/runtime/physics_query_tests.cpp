// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cmath>
#include <optional>
#include <vector>

#include <core/math/constants.hpp>
#include <core/math/quat.hpp>
#include <core/math/ray.hpp>
#include <core/math/vec3.hpp>
#include <runtime/node.hpp>
#include <runtime/physics/physics_world.hpp>
#include <tests/runtime/physics_fixture.hpp>

namespace
{
    namespace math = core::math;
    namespace physics = runtime::physics;

    // Unit cubes centred at x = 0, 3 and 6 on layers 0, 1 and 2, the last a trigger, stepped into the world.
    struct query_fixture : tests::physics_fixture
    {
        query_fixture()
        {
            for (std::uint32_t index = 0; index < 3; ++index)
            {
                physics::collider_state& box = add_box(
                    math::vec3{3.0f * static_cast<float>(index), 0.0f, 0.0f}, math::vec3{0.5f, 0.5f, 0.5f}, index);
                box.settings.is_trigger = index == 2;
                boxes.push_back(box.owner);
            }
            step(step_seconds);
        }

        std::vector<runtime::node*> boxes;
    };

    const math::vec3 k_along_x{1.0f, 0.0f, 0.0f};
    const math::vec3 k_start{-5.0f, 0.0f, 0.0f};
} // namespace

TEST_CASE("physics query: a sphere cast hits the first body in its way, where its surface meets the sphere")
{
    query_fixture fixture;
    const std::optional<physics::raycast_hit> hit = fixture.world.sphere_cast(k_start, 0.25f, k_along_x * 3.0f, 20.0f);
    REQUIRE(hit.has_value());
    CHECK(hit->node == fixture.boxes[0]);
    // The sphere's centre stops a radius short of the face at x = -0.5.
    CHECK(hit->distance == doctest::Approx(4.25f).epsilon(0.01));
    CHECK(hit->point.x == doctest::Approx(-0.5f).epsilon(0.01));
    CHECK(hit->normal.x == doctest::Approx(-1.0f).epsilon(0.01));
    CHECK_FALSE(hit->trigger);

    // Too short to reach it, or cast the other way, it hits nothing.
    CHECK_FALSE(fixture.world.sphere_cast(k_start, 0.25f, k_along_x, 4.0f).has_value());
    CHECK_FALSE(fixture.world.sphere_cast(k_start, 0.25f, -k_along_x, 20.0f).has_value());
    // A sphere wider than the gap above the boxes hits them; one passing over them does not.
    const math::vec3 above{-5.0f, 0.0f, 1.0f};
    CHECK(fixture.world.sphere_cast(above, 0.6f, k_along_x, 20.0f).has_value());
    CHECK_FALSE(fixture.world.sphere_cast(above, 0.4f, k_along_x, 20.0f).has_value());
}

TEST_CASE("physics query: a shape cast sees only the layers its mask names, and triggers only when asked")
{
    query_fixture fixture;
    const std::optional<physics::raycast_hit> second =
        fixture.world.sphere_cast(k_start, 0.25f, k_along_x, 20.0f, false, 1u << 1);
    REQUIRE(second.has_value());
    CHECK(second->node == fixture.boxes[1]);
    CHECK(second->distance == doctest::Approx(7.25f).epsilon(0.01));

    CHECK_FALSE(fixture.world.sphere_cast(k_start, 0.25f, k_along_x, 20.0f, false, 1u << 2).has_value());
    const std::optional<physics::raycast_hit> trigger =
        fixture.world.sphere_cast(k_start, 0.25f, k_along_x, 20.0f, true, 1u << 2);
    REQUIRE(trigger.has_value());
    CHECK(trigger->node == fixture.boxes[2]);
    CHECK(trigger->trigger);

    const math::quat level{};
    const std::optional<physics::raycast_hit> box =
        fixture.world.box_cast(k_start, math::vec3{0.5f, 0.5f, 0.5f}, level, k_along_x, 20.0f, false, 0b110);
    REQUIRE(box.has_value());
    CHECK(box->node == fixture.boxes[1]);
    const std::optional<physics::raycast_hit> capsule =
        fixture.world.capsule_cast(k_start, 0.25f, 0.5f, level, k_along_x, 20.0f, true, 0b100);
    REQUIRE(capsule.has_value());
    CHECK(capsule->node == fixture.boxes[2]);
}

TEST_CASE("physics query: a box cast is turned by its rotation")
{
    query_fixture fixture;
    // A thin slab cast along +x: lying flat it slides under nothing; stood up along z it is as wide as before.
    const math::vec3 slab{0.1f, 2.0f, 0.1f};
    const math::vec3 under{-5.0f, 0.0f, -0.8f};
    CHECK_FALSE(fixture.world.box_cast(under, slab, math::quat{}, k_along_x, 20.0f).has_value());
    const math::quat stood = math::quat_from_euler(math::vec3{math::half_pi, 0.0f, 0.0f});
    const std::optional<physics::raycast_hit> hit = fixture.world.box_cast(under, slab, stood, k_along_x, 20.0f);
    REQUIRE(hit.has_value());
    CHECK(hit->node == fixture.boxes[0]);
    CHECK(hit->distance == doctest::Approx(4.4f).epsilon(0.01));
}

TEST_CASE("physics query: a capsule cast and a capsule overlap run along the local z of their rotation")
{
    query_fixture fixture;
    // Upright at z = 1.5, a capsule of half height 1 reaches down to z = 0.25, into the boxes' height.
    const math::vec3 high{-5.0f, 0.0f, 1.5f};
    CHECK(fixture.world.capsule_cast(high, 0.25f, 1.0f, math::quat{}, k_along_x, 20.0f).has_value());
    // Lying along x there, it passes over them.
    const math::quat lying = math::quat_from_euler(math::vec3{0.0f, math::half_pi, 0.0f});
    CHECK_FALSE(fixture.world.capsule_cast(high, 0.25f, 1.0f, lying, k_along_x, 20.0f).has_value());

    // Lying along x between the first two boxes, it reaches both; upright there it reaches neither.
    const math::vec3 between{1.5f, 0.0f, 0.0f};
    CHECK(fixture.world.overlap_capsule(between, 0.25f, 1.0f, lying) ==
          std::vector<runtime::node*>{fixture.boxes[0], fixture.boxes[1]});
    CHECK(fixture.world.overlap_capsule(between, 0.25f, 1.0f, math::quat{}).empty());
    CHECK(fixture.world.overlap_capsule(between, 0.25f, 1.0f, lying, false, 1u << 1) ==
          std::vector<runtime::node*>{fixture.boxes[1]});
    // From the second box to past the third, the trigger comes in only when asked for.
    const math::vec3 later{4.5f, 0.0f, 0.0f};
    CHECK(fixture.world.overlap_capsule(later, 0.25f, 1.25f, lying) == std::vector<runtime::node*>{fixture.boxes[1]});
    CHECK(fixture.world.overlap_capsule(later, 0.25f, 1.25f, lying, true) ==
          std::vector<runtime::node*>{fixture.boxes[1], fixture.boxes[2]});
}

TEST_CASE("physics query: a shape that starts out touching a body hits it at distance 0")
{
    query_fixture fixture;
    const std::optional<physics::raycast_hit> inside =
        fixture.world.sphere_cast(math::vec3{0.0f, 0.0f, 0.0f}, 0.25f, k_along_x, 1.0f);
    REQUIRE(inside.has_value());
    CHECK(inside->node == fixture.boxes[0]);
    CHECK(inside->distance == doctest::Approx(0.0f));
}

TEST_CASE("physics query: a shape cast or overlap with no size, no direction or no distance finds nothing")
{
    query_fixture fixture;
    const math::quat level{};
    CHECK_FALSE(fixture.world.sphere_cast(k_start, 0.0f, k_along_x, 20.0f).has_value());
    CHECK_FALSE(fixture.world.sphere_cast(k_start, 0.25f, math::vec3{}, 20.0f).has_value());
    CHECK_FALSE(fixture.world.sphere_cast(k_start, 0.25f, k_along_x, 0.0f).has_value());
    CHECK_FALSE(fixture.world.sphere_cast(k_start, 0.25f, k_along_x, INFINITY).has_value());
    CHECK_FALSE(fixture.world.box_cast(k_start, math::vec3{0.5f, 0.0f, 0.5f}, level, k_along_x, 20.0f).has_value());
    CHECK_FALSE(fixture.world.capsule_cast(k_start, 0.25f, -1.0f, level, k_along_x, 20.0f).has_value());
    CHECK(fixture.world.overlap_capsule(math::vec3{}, NAN, 1.0f, level).empty());
    // A capsule with no cylinder is a sphere.
    CHECK(fixture.world.capsule_cast(k_start, 0.25f, 0.0f, level, k_along_x, 20.0f).has_value());
    CHECK(fixture.world.overlap_capsule(math::vec3{}, 0.25f, 0.0f, level) ==
          std::vector<runtime::node*>{fixture.boxes[0]});
}

TEST_CASE("physics query: a world that is not up answers no shape cast")
{
    physics::world world;
    CHECK_FALSE(world.sphere_cast(k_start, 0.25f, k_along_x, 20.0f).has_value());
    CHECK(world.overlap_capsule(math::vec3{}, 0.25f, 1.0f, math::quat{}).empty());
}

TEST_CASE("physics query: a raycast passes through the bodies of the nodes it is told to ignore")
{
    query_fixture fixture;
    const math::ray ray{k_start, k_along_x};
    const std::optional<physics::raycast_hit> first = fixture.world.raycast(ray, 20.0f);
    REQUIRE(first.has_value());
    CHECK(first->node == fixture.boxes[0]);

    // Ignoring the first box, the ray goes on to the second, which a ray starting inside the first reaches too.
    const runtime::node* first_box[] = {fixture.boxes[0]};
    const std::optional<physics::raycast_hit> second =
        fixture.world.raycast(ray, 20.0f, false, physics::world::all_layers, first_box);
    REQUIRE(second.has_value());
    CHECK(second->node == fixture.boxes[1]);
    CHECK(second->distance == doctest::Approx(7.5f).epsilon(0.01));
    const math::ray from_inside{math::vec3{0.0f, 0.0f, 0.0f}, k_along_x};
    const std::optional<physics::raycast_hit> out =
        fixture.world.raycast(from_inside, 20.0f, false, physics::world::all_layers, first_box);
    REQUIRE(out.has_value());
    CHECK(out->node == fixture.boxes[1]);

    // Both solid boxes ignored, and the trigger left out, nothing is hit; the mask still applies with an ignore list.
    const runtime::node* both[] = {fixture.boxes[0], fixture.boxes[1]};
    CHECK_FALSE(fixture.world.raycast(ray, 20.0f, false, physics::world::all_layers, both).has_value());
    CHECK_FALSE(fixture.world.raycast(ray, 20.0f, false, 1u << 0, first_box).has_value());
}
