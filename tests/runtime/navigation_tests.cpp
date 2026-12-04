// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

#include <core/math/vec3.hpp>
#include <rendering_engine/render_world.hpp>
#include <runtime/components/collider_component.hpp>
#include <runtime/components/nav_agent_component.hpp>
#include <runtime/components/nav_link_component.hpp>
#include <runtime/components/navmesh_component.hpp>
#include <runtime/engine_services.hpp>
#include <runtime/navigation/navigation_world.hpp>
#include <runtime/node.hpp>
#include <runtime/reflection.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_manager.hpp>

// A navigation world over a scene of its own: the scene's manager hands its
// scenes services holding only the navigation, so the colliders attach
// without a physics world and the navigation components find the world.
// The world is stepped by hand, as the engine's navigation system would.

namespace
{
    namespace math = core::math;

    constexpr float k_step = 1.0f / 32.0f;

    struct navigation_fixture
    {
        navigation_fixture()
        {
            services.navigation = &navigation;
            scenes.init();
        }

        ~navigation_fixture()
        {
            scenes.quit();
        }

        navigation_fixture(const navigation_fixture&) = delete;
        navigation_fixture& operator=(const navigation_fixture&) = delete;

        runtime::scene& scene()
        {
            return scenes.persistent_scene();
        }

        // A static box collider of @p half_extents at @p position.
        runtime::node& add_box(const math::vec3& position, const math::vec3& half_extents, const char* name = "box")
        {
            runtime::node& made = scene().create_node(core::string_id{name});
            made.transform.set_position(position);
            made.add_component(runtime::collider_component::box(half_extents));
            return made;
        }

        // A ground of 20 by 20 metres, its top at z = 0.
        void add_ground()
        {
            add_box(math::vec3{0.0f, 0.0f, -0.5f}, math::vec3{10.0f, 10.0f, 0.5f}, "ground");
        }

        void build()
        {
            runtime::node& owner = scene().create_node(core::string_id{"navmesh"});
            owner.add_component(runtime::navmesh_component{});
            scenes.propagate_transforms();
            navigation.update(0.0f);
            REQUIRE(navigation.ready());
        }

        void step(int count)
        {
            for (int i = 0; i < count; ++i)
            {
                scenes.propagate_transforms();
                navigation.update(k_step);
            }
        }

        runtime::navigation::world navigation;
        runtime::engine_services services;
        rendering_engine::render_world world;
        runtime::scene_manager scenes{world, &services};
    };

    float distance_2d(const math::vec3& a, const math::vec3& b)
    {
        return std::hypot(a.x - b.x, a.y - b.y);
    }

    float path_length(const std::vector<math::vec3>& path)
    {
        float length = 0.0f;
        for (std::size_t i = 1; i < path.size(); ++i)
        {
            length += distance_2d(path[i - 1], path[i]);
        }
        return length;
    }

    // A wall across the ground at x = 0, from one edge to the other, with a
    // gap of two metres at y = 0; the door that fills the gap is returned.
    runtime::node& add_wall_with_door(navigation_fixture& fixture)
    {
        fixture.add_box(math::vec3{0.0f, 6.0f, 1.0f}, math::vec3{0.25f, 5.0f, 1.0f}, "wall_north");
        fixture.add_box(math::vec3{0.0f, -6.0f, 1.0f}, math::vec3{0.25f, 5.0f, 1.0f}, "wall_south");
        runtime::node& door = fixture.add_box(math::vec3{0.0f, 0.0f, 1.0f}, math::vec3{0.25f, 1.0f, 1.0f}, "door");
        door.set_active(false);
        return door;
    }
} // namespace

TEST_CASE("navigation: a path goes around an obstacle between its ends")
{
    navigation_fixture fixture;
    fixture.add_ground();
    // A wall across the middle, open past |y| = 6.
    fixture.add_box(math::vec3{0.0f, 0.0f, 1.0f}, math::vec3{0.5f, 6.0f, 1.0f}, "wall");
    fixture.build();

    const math::vec3 from{-5.0f, 0.0f, 0.0f};
    const math::vec3 to{5.0f, 0.0f, 0.0f};
    const std::vector<math::vec3> path = fixture.navigation.find_path(from, to);
    REQUIRE(path.size() >= 3);
    CHECK(distance_2d(path.front(), from) < 0.1f);
    CHECK(distance_2d(path.back(), to) < 0.1f);
    // Around the wall's end, not through it.
    CHECK(std::any_of(path.begin(), path.end(), [](const math::vec3& point) { return std::fabs(point.y) > 6.0f; }));
    CHECK(path_length(path) > 12.0f);

    // A walk straight at the wall stops at it; one beside it does not.
    const std::optional<math::vec3> hit = fixture.navigation.raycast(from, to);
    REQUIRE(hit.has_value());
    CHECK(hit->x < -0.5f);
    CHECK_FALSE(fixture.navigation.raycast(math::vec3{-5.0f, 8.0f, 0.0f}, math::vec3{5.0f, 8.0f, 0.0f}).has_value());

    // Points on the wall's top are not walkable for an agent 1.8 m tall
    // under nothing, but the ground beside it is.
    const std::optional<math::vec3> snapped = fixture.navigation.nearest_point(math::vec3{-5.0f, 0.0f, 0.3f});
    REQUIRE(snapped.has_value());
    CHECK(std::fabs(snapped->z) < 0.3f);
}

TEST_CASE("navigation: closing a door builds only the tiles it touches, and the path no longer goes through it")
{
    navigation_fixture fixture;
    fixture.add_ground();
    runtime::node& door = add_wall_with_door(fixture);
    fixture.build();
    const std::size_t tiles = fixture.navigation.tile_count();
    const std::uint64_t built = fixture.navigation.tiles_built();

    const math::vec3 from{-5.0f, 0.0f, 0.0f};
    const math::vec3 to{5.0f, 0.0f, 0.0f};
    std::vector<math::vec3> path = fixture.navigation.find_path(from, to);
    REQUIRE_FALSE(path.empty());
    CHECK(distance_2d(path.back(), to) < 0.1f);

    door.set_active(true);
    fixture.step(1);
    const std::uint64_t rebuilt = fixture.navigation.tiles_built() - built;
    CHECK(rebuilt > 0);
    CHECK(rebuilt < tiles);
    path = fixture.navigation.find_path(from, to);
    // The closest the mesh gets is the near side of the wall.
    CHECK((path.empty() || distance_2d(path.back(), to) > 4.0f));

    door.set_active(false);
    fixture.step(1);
    path = fixture.navigation.find_path(from, to);
    REQUIRE_FALSE(path.empty());
    CHECK(distance_2d(path.back(), to) < 0.1f);
}

TEST_CASE("navigation: an agent walks to its destination, and plans again when a door closes on its way")
{
    navigation_fixture fixture;
    fixture.add_ground();
    runtime::node& door = add_wall_with_door(fixture);
    fixture.build();

    runtime::node& walker = fixture.scene().create_node(core::string_id{"walker"});
    walker.transform.set_position(math::vec3{-5.0f, 0.0f, 0.0f});
    auto* agent = walker.add_component(runtime::nav_agent_component{});
    REQUIRE(agent != nullptr);
    fixture.step(1);
    CHECK(agent->on_mesh());
    agent->set_destination(math::vec3{5.0f, 0.0f, 0.0f});

    // Shut the door while it walks: it cannot get through, and holds on the
    // near side.
    fixture.step(16);
    door.set_active(true);
    fixture.step(32 * 6);
    CHECK_FALSE(agent->arrived());
    CHECK(walker.world_position().x < 0.0f);

    // Open again: it walks through and arrives.
    door.set_active(false);
    fixture.step(32 * 8);
    CHECK(agent->arrived());
    CHECK(distance_2d(walker.world_position(), math::vec3{5.0f, 0.0f, 0.0f}) <= agent->radius() + 0.01f);
}

TEST_CASE("navigation: agents walking at each other steer apart and both arrive")
{
    navigation_fixture fixture;
    fixture.add_ground();
    fixture.build();

    runtime::node& left = fixture.scene().create_node(core::string_id{"left"});
    left.transform.set_position(math::vec3{-4.0f, 0.0f, 0.0f});
    auto* left_agent = left.add_component(runtime::nav_agent_component{});
    runtime::node& right = fixture.scene().create_node(core::string_id{"right"});
    right.transform.set_position(math::vec3{4.0f, 0.0f, 0.0f});
    auto* right_agent = right.add_component(runtime::nav_agent_component{});
    fixture.step(1);
    left_agent->set_destination(math::vec3{4.0f, 0.0f, 0.0f});
    right_agent->set_destination(math::vec3{-4.0f, 0.0f, 0.0f});

    float closest = 100.0f;
    for (int i = 0; i < 32 * 10; ++i)
    {
        fixture.step(1);
        closest = std::min(closest, distance_2d(left.world_position(), right.world_position()));
    }
    // They passed each other without overlapping.
    CHECK(closest > left_agent->radius());
    CHECK(left_agent->arrived());
    CHECK(right_agent->arrived());
}

TEST_CASE("navigation: a link joins ground the walkable area does not")
{
    navigation_fixture fixture;
    // Two platforms with a gap of two metres between them.
    fixture.add_box(math::vec3{-6.0f, 0.0f, -0.5f}, math::vec3{5.0f, 5.0f, 0.5f}, "west");
    fixture.add_box(math::vec3{6.0f, 0.0f, -0.5f}, math::vec3{5.0f, 5.0f, 0.5f}, "east");
    fixture.build();

    const math::vec3 from{-6.0f, 0.0f, 0.0f};
    const math::vec3 to{6.0f, 0.0f, 0.0f};
    std::vector<math::vec3> path = fixture.navigation.find_path(from, to);
    CHECK((path.empty() || distance_2d(path.back(), to) > 2.0f));

    runtime::node& jump = fixture.scene().create_node(core::string_id{"jump"});
    jump.transform.set_position(math::vec3{-1.5f, 0.0f, 0.0f});
    jump.add_component(runtime::nav_link_component{.end = math::vec3{3.0f, 0.0f, 0.0f}, .radius = 0.5f});
    fixture.step(1);
    path = fixture.navigation.find_path(from, to);
    REQUIRE_FALSE(path.empty());
    CHECK(distance_2d(path.back(), to) < 0.1f);
}

TEST_CASE("navigation: the components are registered under the names scene files use")
{
    const runtime::type_registry& registry = runtime::default_type_registry();
    const runtime::type_info* navmesh = registry.find(std::string_view{"navmesh"});
    REQUIRE(navmesh != nullptr);
    CHECK(navmesh->find_field("agent_radius") != nullptr);
    const runtime::type_info* agent = registry.find(std::string_view{"nav_agent"});
    REQUIRE(agent != nullptr);
    CHECK(agent->find_field("max_speed") != nullptr);
    const runtime::type_info* link = registry.find(std::string_view{"nav_link"});
    REQUIRE(link != nullptr);
    CHECK(link->find_field("end") != nullptr);
}
