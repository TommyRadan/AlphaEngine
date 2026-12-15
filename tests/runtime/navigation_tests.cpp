// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <assets/asset_database.hpp>
#include <assets/behavior_tree.hpp>
#include <assets/cook.hpp>
#include <assets/derived_data_cache.hpp>
#include <assets/image.hpp>
#include <assets/nav_volume.hpp>
#include <assets/navmesh_data.hpp>
#include <assets/terrain.hpp>
#include <assets/terrain_tiles.hpp>
#include <core/log.hpp>
#include <core/math/dvec3.hpp>
#include <core/math/vec3.hpp>
#include <core/os/os.hpp>
#include <core/vfs/vfs.hpp>
#include <rendering_engine/render_world.hpp>
#include <runtime/components/behavior_tree_component.hpp>
#include <runtime/components/collider_component.hpp>
#include <runtime/components/nav_agent_component.hpp>
#include <runtime/components/nav_area_component.hpp>
#include <runtime/components/nav_link_component.hpp>
#include <runtime/components/nav_volume_component.hpp>
#include <runtime/components/navmesh_component.hpp>
#include <runtime/components/terrain_component.hpp>
#include <runtime/crowd/crowd_navigation.hpp>
#include <runtime/crowd/crowd_world.hpp>
#include <runtime/engine_services.hpp>
#include <runtime/navigation/navigation_settings.hpp>
#include <runtime/navigation/navigation_world.hpp>
#include <runtime/node.hpp>
#include <runtime/reflection.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_manager.hpp>
#include <tests/support/test_support.hpp>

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
        runtime::node& add_box(const math::dvec3& position, const math::vec3& half_extents, const char* name = "box")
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

        // The navigation mesh of the scene, its node at @p at.
        void build(std::shared_ptr<const runtime::baked_navmesh> baked = nullptr,
                   const assets::navmesh::build_settings& settings = {},
                   const math::dvec3& at = {})
        {
            runtime::node& owner = scene().create_node(core::string_id{"navmesh"});
            owner.transform.set_position(at);
            runtime::navmesh_component mesh{settings};
            mesh.set_baked(std::move(baked));
            owner.add_component(std::move(mesh));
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

    double distance_2d(const math::dvec3& a, const math::dvec3& b)
    {
        return std::hypot(a.x - b.x, a.y - b.y);
    }

    double path_length(const std::vector<math::dvec3>& path)
    {
        double length = 0.0;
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

TEST_CASE("navigation: a mesh covers a terrain's heightfield, and leaves out its holes")
{
    navigation_fixture fixture;
    // 33 × 33 samples of gentle hills, a sample every 2 m over 64 m, with a
    // hole over the 4 × 4 cells from column 20, row 10: x from +8 to +16 m,
    // y from +12 to +4 m.
    assets::heightmap heights;
    heights.resolution = 33;
    heights.samples.resize(33u * 33u);
    for (std::uint32_t row = 0; row < 33; ++row)
    {
        for (std::uint32_t column = 0; column < 33; ++column)
        {
            const double wave = std::sin(column * 0.35) * std::cos(row * 0.27);
            heights.samples[row * 33u + column] = static_cast<std::uint16_t>(32768.0 + 6000.0 * wave);
        }
    }
    assets::image splat{32, 32, assets::color{255, 0, 0, 0}};
    for (std::uint32_t y = 10; y < 14; ++y)
    {
        for (std::uint32_t x = 20; x < 24; ++x)
        {
            splat.set_pixel(x, y, assets::color{0, 0, 0, 0});
        }
    }
    runtime::node& ground = fixture.scene().create_node(core::string_id{"terrain"});
    ground.transform.set_position(math::dvec3{0.0, 0.0, -2.0});
    runtime::terrain_component terrain;
    terrain.size = 64.0f;
    terrain.height_scale = 16.0f;
    terrain.set_heightmap(std::move(heights));
    terrain.set_splat_map(std::move(splat));
    const runtime::terrain_component* placed = ground.add_component(std::move(terrain));
    runtime::physics::collider_settings shape;
    shape.shape = runtime::physics::collider_shape::heightfield;
    ground.add_component(runtime::collider_component{shape});
    assets::navmesh::build_settings settings;
    settings.cell_size = 0.5f;
    settings.cell_height = 0.2f;
    fixture.build(nullptr, settings);

    const auto surface = [&](double x, double y)
    {
        const std::optional<float> height = placed->height_at(ground, static_cast<float>(x), static_cast<float>(y));
        REQUIRE(height.has_value());
        return static_cast<double>(*height);
    };
    for (const math::dvec3& at :
         {math::dvec3{-20.0, -20.0, 0.0}, math::dvec3{18.0, -12.0, 0.0}, math::dvec3{-6.0, 22.0, 0.0}})
    {
        const std::optional<math::dvec3> point =
            fixture.navigation.nearest_point(math::dvec3{at.x, at.y, surface(at.x, at.y)});
        REQUIRE(point.has_value());
        CHECK(distance_2d(*point, at) < 0.5);
        CHECK(std::abs(point->z - surface(point->x, point->y)) < 0.6);
    }

    const math::dvec3 from{-20.0, -20.0, surface(-20.0, -20.0)};
    const math::dvec3 to{20.0, 22.0, surface(20.0, 22.0)};
    const std::vector<math::dvec3> path = fixture.navigation.find_path(from, to);
    REQUIRE(path.size() >= 2);
    CHECK(distance_2d(path.back(), to) < 0.5);
    for (const math::dvec3& corner : path)
    {
        CHECK(std::abs(corner.z - surface(corner.x, corner.y)) < 0.6);
    }

    // The ground nearest the middle of the hole lies on its rim, not in it.
    const std::optional<math::dvec3> rim = fixture.navigation.nearest_point(math::dvec3{12.0, 8.0, surface(6.0, 8.0)});
    if (rim.has_value())
    {
        CHECK((rim->x < 8.1 || rim->x > 15.9 || rim->y < 4.1 || rim->y > 11.9));
    }

    // A terrain that does not change is neither triangulated again nor
    // gathered, and builds nothing; new heights build the tiles over it.
    const std::uint64_t built = fixture.navigation.tiles_built();
    const std::uint64_t collected = fixture.navigation.triangles_collected();
    fixture.step(4);
    CHECK(fixture.navigation.tiles_built() == built);
    CHECK(fixture.navigation.triangles_collected() == collected);
    assets::heightmap flat;
    flat.resolution = 33;
    flat.samples.assign(33u * 33u, 32768);
    runtime::terrain_component* editable = ground.get_component<runtime::terrain_component>();
    REQUIRE(editable != nullptr);
    editable->set_heightmap(std::move(flat));
    fixture.step(4);
    CHECK(fixture.navigation.tiles_built() > built);
    CHECK(fixture.navigation.triangles_collected() > collected);
    const std::optional<math::dvec3> level = fixture.navigation.nearest_point(math::dvec3{-20.0, -20.0, 6.0});
    REQUIRE(level.has_value());
    CHECK(level->z == doctest::Approx(6.0).epsilon(0.05));
}

TEST_CASE("navigation: an update that builds no tile gathers no geometry, and a terrain of holes is made once")
{
    navigation_fixture fixture;
    fixture.add_ground();
    runtime::node& crate = fixture.add_box(math::vec3{3.0f, 3.0f, 0.5f}, math::vec3{0.5f, 0.5f, 0.5f}, "crate");
    // A terrain whose splat map cuts every sample: its surface has no triangle.
    assets::heightmap heights;
    heights.resolution = 17;
    heights.samples.assign(17u * 17u, 32768);
    runtime::node& holes = fixture.scene().create_node(core::string_id{"holes"});
    holes.transform.set_position(math::dvec3{30.0, 0.0, 0.0});
    runtime::terrain_component terrain;
    terrain.size = 16.0f;
    terrain.height_scale = 4.0f;
    terrain.set_heightmap(std::move(heights));
    terrain.set_splat_map(assets::image{16, 16, assets::color{0, 0, 0, 0}});
    holes.add_component(std::move(terrain));
    runtime::physics::collider_settings shape;
    shape.shape = runtime::physics::collider_shape::heightfield;
    holes.add_component(runtime::collider_component{shape});
    fixture.build();

    const std::uint64_t collected = fixture.navigation.triangles_collected();
    const std::uint64_t triangulated = fixture.navigation.terrains_triangulated();
    CHECK(triangulated >= 1);
    fixture.step(8);
    CHECK(fixture.navigation.triangles_collected() == collected);
    CHECK(fixture.navigation.terrains_triangulated() == triangulated);

    // A crate that moves dirties tiles, and they are built from the geometry gathered.
    crate.transform.set_position(math::dvec3{-3.0, -3.0, 0.5});
    fixture.step(1);
    CHECK(fixture.navigation.triangles_collected() > collected);
}

TEST_CASE("navigation: a path goes around an obstacle between its ends")
{
    navigation_fixture fixture;
    fixture.add_ground();
    // A wall across the middle, open past |y| = 6.
    fixture.add_box(math::vec3{0.0f, 0.0f, 1.0f}, math::vec3{0.5f, 6.0f, 1.0f}, "wall");
    fixture.build();

    const math::vec3 from{-5.0f, 0.0f, 0.0f};
    const math::vec3 to{5.0f, 0.0f, 0.0f};
    const std::vector<math::dvec3> path = fixture.navigation.find_path(from, to);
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

TEST_CASE("navigation: a crowd's flow field over the mesh leads around the wall the mesh goes around")
{
    navigation_fixture fixture;
    fixture.add_ground();
    fixture.add_box(math::vec3{0.0f, 0.0f, 1.0f}, math::vec3{0.5f, 6.0f, 1.0f}, "wall");
    fixture.build();

    const runtime::crowd::flow_grid grid = runtime::crowd::grid_from_navigation(
        fixture.navigation, math::dvec3{-9.0, -9.0, -1.0}, math::dvec3{9.0, 9.0, 1.0}, 0.5f);
    CHECK(grid.width == 36);
    CHECK(grid.height == 36);
    // The wall's cells are blocked, the open ground's walkable.
    CHECK(grid.costs[*grid.cell_at(math::dvec3{0.0, 0.0, 0.0})] == runtime::crowd::blocked_cell);
    CHECK(grid.costs[*grid.cell_at(math::dvec3{-5.0, 0.0, 0.0})] != runtime::crowd::blocked_cell);
    CHECK(grid.costs[*grid.cell_at(math::dvec3{0.0, 8.0, 0.0})] != runtime::crowd::blocked_cell);

    const runtime::crowd::flow_field field = runtime::crowd::build_flow_field(grid, math::dvec3{5.0, 0.0, 0.0});
    CHECK(field.reachable(*grid.cell_at(math::dvec3{-5.0, 0.0, 0.0})));
    // From behind the wall the way leads to one of its ends, not into it.
    CHECK(std::fabs(field.direction_at(math::dvec3{-1.5, 0.2, 0.0}).y) > 0.5f);

    runtime::crowd::crowd_world crowds;
    const auto kind = crowds.add_archetype(runtime::crowd::archetype{.name = "walker", .max_speed = 2.0f});
    const auto flow = crowds.add_flow_field(field);
    const runtime::crowd::agent_handle agent = crowds.spawn(kind, math::dvec3{-5.0, 0.0, 0.0});
    REQUIRE(crowds.set_flow(agent, flow));
    for (int i = 0; i < 600 && !crowds.get(agent)->arrived; ++i)
    {
        crowds.update(0.05);
        // Never on a blocked cell.
        CHECK(grid.costs[*grid.cell_at(crowds.get(agent)->position)] != runtime::crowd::blocked_cell);
    }
    CHECK(crowds.get(agent)->arrived);
    CHECK(distance_2d(crowds.get(agent)->position, math::dvec3{5.0, 0.0, 0.0}) < 0.6);
}

TEST_CASE(
    "navigation: a promoted crowd agent walks the mesh as a nav_agent to where it was going, and keeps it demoted")
{
    navigation_fixture fixture;
    fixture.services.scenes = &fixture.scenes;
    fixture.add_ground();
    fixture.add_box(math::vec3{0.0f, 0.0f, 1.0f}, math::vec3{0.5f, 6.0f, 1.0f}, "wall");
    fixture.build();

    runtime::crowd::crowd_world crowds;
    crowds.set_services(&fixture.services);
    crowds.set_lod(runtime::crowd::lod_settings{.automatic = false});
    const auto kind = crowds.add_archetype(runtime::crowd::archetype{.name = "walker", .max_speed = 2.0f});
    const runtime::crowd::agent_handle agent = crowds.spawn(kind, math::dvec3{-5.0, 0.0, 0.0});
    crowds.set_goal(agent, math::dvec3{5.0, 0.0, 0.0});
    runtime::node* promoted = crowds.promote(agent);
    REQUIRE(promoted != nullptr);
    auto* walker = promoted->get_component<runtime::nav_agent_component>();
    REQUIRE(walker != nullptr);
    CHECK(walker->radius() == doctest::Approx(0.3f));
    CHECK(walker->max_speed() == doctest::Approx(2.0f));
    REQUIRE(walker->has_destination());
    CHECK(distance_2d(walker->destination(), math::dvec3{5.0, 0.0, 0.0}) < 1.0e-6);

    // The navigation walks the node around the wall; the agent follows it.
    for (int i = 0; i < 600 && !crowds.get(agent)->arrived; ++i)
    {
        fixture.step(1);
        crowds.update_levels();
    }
    CHECK(crowds.get(agent)->arrived);
    CHECK(distance_2d(crowds.get(agent)->position, math::dvec3{5.0, 0.0, 0.0}) < 1.0);

    // Demoted, it stays arrived where the node stopped.
    const math::dvec3 stopped = promoted->world_position();
    REQUIRE(crowds.demote(agent));
    fixture.scenes.apply_deferred();
    CHECK(crowds.get(agent)->arrived);
    CHECK(crowds.get(agent)->position == stopped);
    crowds.update(0.05);
    CHECK(distance_2d(crowds.get(agent)->position, stopped) < 1.0e-6);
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
    std::vector<math::dvec3> path = fixture.navigation.find_path(from, to);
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

    double closest = 100.0;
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
    std::vector<math::dvec3> path = fixture.navigation.find_path(from, to);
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
    const runtime::field_info* baked = navmesh->find_field("baked");
    REQUIRE(baked != nullptr);
    CHECK(baked->kind == runtime::field_kind::asset_ref);
    CHECK(baked->asset_type == "navmesh");
    const runtime::type_info* agent = registry.find(std::string_view{"nav_agent"});
    REQUIRE(agent != nullptr);
    CHECK(agent->find_field("max_speed") != nullptr);
    const runtime::type_info* link = registry.find(std::string_view{"nav_link"});
    REQUIRE(link != nullptr);
    CHECK(link->find_field("end") != nullptr);
    CHECK(link->find_field("area") != nullptr);
    CHECK(agent->find_field("agent_type") != nullptr);
    CHECK(agent->find_field("exclude_flags") != nullptr);
    CHECK(agent->find_field("area_costs") != nullptr);
    CHECK(agent->find_field("flying") != nullptr);
    const runtime::type_info* volume = registry.find(std::string_view{"nav_volume"});
    REQUIRE(volume != nullptr);
    CHECK(volume->find_field("half_extents") != nullptr);
    CHECK(volume->find_field("voxel_size") != nullptr);
    const runtime::field_info* baked_volume = volume->find_field("baked");
    REQUIRE(baked_volume != nullptr);
    CHECK(baked_volume->asset_type == "navvolume");
    const runtime::type_info* area = registry.find(std::string_view{"nav_area"});
    REQUIRE(area != nullptr);
    CHECK(area->find_field("area") != nullptr);
    CHECK(area->find_field("half_extents") != nullptr);
}

namespace
{
    // The areas of the tests below: a swamp that costs ten times the ground, a road, a door that carries the
    // door flag besides walking and a jump link's area with a flag of its own.
    runtime::navigation::area_table test_areas()
    {
        runtime::navigation::navigation_settings settings;
        settings.flags = {"door", "jump"};
        settings.areas = {{.name = "swamp", .cost = 10.0f},
                          {.name = "road", .cost = 1.0f},
                          {.name = "door", .cost = 1.0f, .flags = {"walk", "door"}},
                          {.name = "jump", .cost = 1.0f, .flags = {"jump"}}};
        std::vector<std::string> problems;
        runtime::navigation::area_table areas = runtime::navigation::resolve_areas(settings, &problems);
        REQUIRE(problems.empty());
        return areas;
    }

    // A box of @p area at @p position, half @p half_extents.
    runtime::node&
    add_area(navigation_fixture& fixture, const math::dvec3& position, const math::vec3& half_extents, const char* area)
    {
        runtime::node& made = fixture.scene().create_node(core::string_id{area});
        made.transform.set_position(position);
        made.add_component(runtime::nav_area_component{.area = area, .half_extents = half_extents});
        return made;
    }

    // The farthest a path strays from the line y = 0.
    double widest(const std::vector<math::dvec3>& path)
    {
        double widest = 0.0;
        for (const math::dvec3& point : path)
        {
            widest = std::max(widest, std::fabs(point.y));
        }
        return widest;
    }
} // namespace

TEST_CASE("navigation: the settings' flags and areas resolve to ids, costs and flag bits, the faults named")
{
    runtime::navigation::navigation_settings settings;
    settings.flags = {"door", "walk", "swim"};
    settings.areas = {{.name = "swamp", .cost = 5.0f, .flags = {"swim", "fly"}},
                      {.name = "road", .cost = 0.5f},
                      {.name = "swamp", .cost = 2.0f},
                      {.name = "mud", .cost = 0.0f}};
    std::vector<std::string> problems;
    const runtime::navigation::area_table areas = runtime::navigation::resolve_areas(settings, &problems);
    // "walk" is the first flag already; "fly" is no flag; the second swamp is left out; mud's cost is not above 0.
    CHECK(problems.size() == 4);
    CHECK(areas.flag_names == std::vector<std::string>{"walk", "door", "swim"});
    CHECK(areas.find_flag("swim") == std::uint16_t{4});
    CHECK(areas.find_area("swamp") == std::uint8_t{1});
    CHECK(areas.find_area("road") == std::uint8_t{2});
    CHECK(areas.find_area("mud") == std::uint8_t{3});
    CHECK(areas.find_area("default") == assets::navmesh::default_area);
    CHECK(areas.find_area("") == assets::navmesh::default_area);
    CHECK_FALSE(areas.find_area("lava").has_value());
    CHECK(areas.costs[1] == doctest::Approx(5.0f));
    CHECK(areas.costs[2] == doctest::Approx(0.5f));
    CHECK(areas.costs[3] == doctest::Approx(1.0f));
    CHECK(areas.flags[1] == 4);
    CHECK(areas.flags[2] == assets::navmesh::walk_flag);
    CHECK(areas.flags[assets::navmesh::default_area] == assets::navmesh::walk_flag);
}

TEST_CASE("navigation: a path takes a longer road over a shorter swamp of higher cost")
{
    navigation_fixture fixture;
    fixture.navigation.set_areas(test_areas());
    fixture.add_ground();
    // A swamp across the straight way, four metres wide, with ground to walk around it at either end.
    add_area(fixture, math::vec3{0.0f, 0.0f, 0.0f}, math::vec3{2.0f, 6.0f, 1.0f}, "swamp");
    // A road around its southern end.
    add_area(fixture, math::vec3{0.0f, -7.5f, 0.0f}, math::vec3{6.0f, 1.0f, 1.0f}, "road");
    fixture.build();

    const math::vec3 from{-6.0f, 0.0f, 0.0f};
    const math::vec3 to{6.0f, 0.0f, 0.0f};
    const std::vector<math::dvec3> path = fixture.navigation.find_path(from, to);
    REQUIRE_FALSE(path.empty());
    CHECK(distance_2d(path.back(), to) < 0.1);
    // Around the swamp, the way is more than twelve metres; through it, twelve.
    CHECK(widest(path) > 5.5);
    CHECK(path_length(path) > 14.0);

    // A filter that makes the swamp cost what the ground does takes the straight way through it.
    runtime::navigation::query_filter cheap;
    cheap.costs = {{"swamp", 1.0f}};
    const std::vector<math::dvec3> straight = fixture.navigation.find_path(from, to, cheap);
    REQUIRE_FALSE(straight.empty());
    CHECK(widest(straight) < 1.0);
    CHECK(path_length(straight) < 12.5);
}

TEST_CASE("navigation: a door excluded for one agent type blocks that type only")
{
    navigation_fixture fixture;
    fixture.navigation.set_areas(test_areas());
    runtime::navigation::agent_type dog;
    dog.name = "dog";
    dog.radius = 0.3f;
    dog.height = 0.8f;
    dog.exclude = {"door"};
    fixture.navigation.set_agent_types({dog});
    fixture.add_ground();
    add_wall_with_door(fixture);
    // The open doorway's floor, a door's area.
    add_area(fixture, math::vec3{0.0f, 0.0f, 0.0f}, math::vec3{0.8f, 1.0f, 1.0f}, "door");
    fixture.build();
    REQUIRE(fixture.navigation.ready("dog"));
    CHECK_FALSE(fixture.navigation.ready("cat"));

    const math::vec3 from{-5.0f, 0.0f, 0.0f};
    const math::vec3 to{5.0f, 0.0f, 0.0f};
    const std::vector<math::dvec3> walked = fixture.navigation.find_path(from, to);
    REQUIRE_FALSE(walked.empty());
    CHECK(distance_2d(walked.back(), to) < 0.1);

    // The dog's mesh has the door's polygons, but its type leaves them out.
    const std::vector<math::dvec3> dog_path = fixture.navigation.find_path(from, to, {.agent_type = "dog"});
    CHECK((dog_path.empty() || distance_2d(dog_path.back(), to) > 2.0));
    CHECK(fixture.navigation.raycast(from, to, {.agent_type = "dog"}).has_value());
    // A query of the default agent's that leaves the doors out is blocked too.
    const std::vector<math::dvec3> no_doors = fixture.navigation.find_path(from, to, {.exclude = {"door"}});
    CHECK((no_doors.empty() || distance_2d(no_doors.back(), to) > 2.0));
    // An unknown agent type finds nothing.
    const tests::scoped_log_level quiet{core::logging::verbosity::fatal};
    CHECK(fixture.navigation.find_path(from, to, {.agent_type = "cat"}).empty());

    // An agent of the dog's type stays on its side; one of the default type walks through.
    runtime::node& dog_node = fixture.scene().create_node(core::string_id{"dog"});
    dog_node.transform.set_position(from);
    auto* dog_agent = dog_node.add_component(runtime::nav_agent_component{});
    dog_agent->set_filter({.agent_type = "dog"});
    runtime::node& person = fixture.scene().create_node(core::string_id{"person"});
    person.transform.set_position(math::vec3{-5.0f, 3.0f, 0.0f});
    auto* person_agent = person.add_component(runtime::nav_agent_component{});
    fixture.step(1);
    REQUIRE(dog_agent->on_mesh());
    REQUIRE(person_agent->on_mesh());
    dog_agent->set_destination(to);
    person_agent->set_destination(math::vec3{5.0f, 3.0f, 0.0f});
    fixture.step(32 * 8);
    CHECK(person_agent->arrived());
    CHECK_FALSE(dog_agent->arrived());
    CHECK(dog_node.world_position().x < 0.0);
}

TEST_CASE("navigation: a link of an area a filter leaves out is not taken")
{
    navigation_fixture fixture;
    fixture.navigation.set_areas(test_areas());
    // Two platforms with a gap of two metres between them, and a jump over it.
    fixture.add_box(math::vec3{-6.0f, 0.0f, -0.5f}, math::vec3{5.0f, 5.0f, 0.5f}, "west");
    fixture.add_box(math::vec3{6.0f, 0.0f, -0.5f}, math::vec3{5.0f, 5.0f, 0.5f}, "east");
    runtime::node& jump = fixture.scene().create_node(core::string_id{"jump"});
    jump.transform.set_position(math::vec3{-1.5f, 0.0f, 0.0f});
    jump.add_component(
        runtime::nav_link_component{.end = math::vec3{3.0f, 0.0f, 0.0f}, .radius = 0.5f, .area = "jump"});
    fixture.build();

    const math::vec3 from{-6.0f, 0.0f, 0.0f};
    const math::vec3 to{6.0f, 0.0f, 0.0f};
    std::vector<math::dvec3> path = fixture.navigation.find_path(from, to);
    REQUIRE_FALSE(path.empty());
    CHECK(distance_2d(path.back(), to) < 0.1);
    path = fixture.navigation.find_path(from, to, {.exclude = {"jump"}});
    CHECK((path.empty() || distance_2d(path.back(), to) > 2.0));
    // A filter that keeps walking alone leaves the jump out as well.
    path = fixture.navigation.find_path(from, to, {.include = {"walk"}});
    CHECK((path.empty() || distance_2d(path.back(), to) > 2.0));
}

TEST_CASE("navigation: moving an area builds only the tiles it touched and touches")
{
    navigation_fixture fixture;
    fixture.navigation.set_areas(test_areas());
    fixture.add_ground();
    runtime::node& swamp = add_area(fixture, math::vec3{0.0f, 0.0f, 0.0f}, math::vec3{2.0f, 6.0f, 1.0f}, "swamp");
    fixture.build();
    const std::uint64_t built = fixture.navigation.tiles_built();
    const std::size_t tiles = fixture.navigation.tile_count();
    const math::vec3 from{-6.0f, 0.0f, 0.0f};
    const math::vec3 to{6.0f, 0.0f, 0.0f};
    CHECK(widest(fixture.navigation.find_path(from, to)) > 5.5);

    // Out of the way, the straight way is free again.
    swamp.transform.set_position(math::vec3{0.0f, 20.0f, 0.0f});
    swamp.set_active(false);
    fixture.step(1);
    const std::uint64_t rebuilt = fixture.navigation.tiles_built() - built;
    CHECK(rebuilt > 0);
    CHECK(rebuilt < tiles);
    CHECK(widest(fixture.navigation.find_path(from, to)) < 1.0);
}

namespace
{
    // The ground and the wall with its door, open or shut.
    void add_level(navigation_fixture& fixture, bool door_shut)
    {
        fixture.add_ground();
        add_wall_with_door(fixture).set_active(door_shut);
    }

    std::shared_ptr<const runtime::baked_navmesh> bake_level(bool door_shut)
    {
        navigation_fixture fixture;
        add_level(fixture, door_shut);
        fixture.build();
        std::optional<assets::navmesh::baked_mesh> baked = fixture.navigation.bake();
        REQUIRE(baked.has_value());
        CHECK(baked->tiles.size() == static_cast<std::size_t>(baked->layout.tiles_x * baked->layout.tiles_z));
        return std::make_shared<const runtime::baked_navmesh>(runtime::baked_navmesh{"level.navmesh", *baked});
    }
} // namespace

TEST_CASE("navigation: a mesh baked from a scene loads in place of building it, and finds the same paths")
{
    const std::shared_ptr<const runtime::baked_navmesh> baked = bake_level(false);
    navigation_fixture fixture;
    add_level(fixture, false);
    fixture.build(baked);
    CHECK(fixture.navigation.tiles_built() == 0);
    CHECK(fixture.navigation.tiles_loaded() == baked->mesh.tiles.size());

    const math::vec3 from{-5.0f, 0.0f, 0.0f};
    const math::vec3 to{5.0f, 0.0f, 0.0f};
    const std::vector<math::dvec3> path = fixture.navigation.find_path(from, to);
    REQUIRE_FALSE(path.empty());
    CHECK(distance_2d(path.back(), to) < 0.1f);

    // The mesh still follows the scene: shutting the door builds its tiles.
    runtime::node* door = fixture.scene().find(core::string_id{"door"});
    REQUIRE(door != nullptr);
    door->set_active(true);
    fixture.step(1);
    CHECK(fixture.navigation.tiles_built() > 0);
    const std::vector<math::dvec3> blocked = fixture.navigation.find_path(from, to);
    CHECK((blocked.empty() || distance_2d(blocked.back(), to) > 4.0f));
}

TEST_CASE("navigation: a baked mesh out of date builds the tiles whose geometry changed, and only those")
{
    const std::shared_ptr<const runtime::baked_navmesh> baked = bake_level(false);
    navigation_fixture fixture;
    // Baked with the door open; the scene has it shut.
    add_level(fixture, true);
    fixture.build(baked);
    const std::size_t tiles = baked->mesh.tiles.size();
    CHECK(fixture.navigation.tiles_built() > 0);
    CHECK(fixture.navigation.tiles_loaded() > 0);
    CHECK(fixture.navigation.tiles_built() + fixture.navigation.tiles_loaded() == tiles);
    const std::vector<math::dvec3> path =
        fixture.navigation.find_path(math::vec3{-5.0f, 0.0f, 0.0f}, math::vec3{5.0f, 0.0f, 0.0f});
    CHECK((path.empty() || distance_2d(path.back(), math::vec3{5.0f, 0.0f, 0.0f}) > 4.0f));
}

TEST_CASE("navigation: a mesh baked with other settings is built whole")
{
    const std::shared_ptr<const runtime::baked_navmesh> baked = bake_level(false);
    navigation_fixture fixture;
    add_level(fixture, false);
    assets::navmesh::build_settings wider;
    wider.agent_radius = 0.6f;
    fixture.build(baked, wider);
    CHECK(fixture.navigation.tiles_loaded() == 0);
    CHECK(fixture.navigation.tiles_built() == baked->mesh.tiles.size());
}

TEST_CASE("navigation: a world with no mesh bakes nothing")
{
    navigation_fixture fixture;
    CHECK_FALSE(fixture.navigation.bake().has_value());
    // A scene with a navmesh component but nothing to build from.
    runtime::node& owner = fixture.scene().create_node(core::string_id{"navmesh"});
    owner.add_component(runtime::navmesh_component{});
    const tests::scoped_log_level quiet{core::logging::verbosity::fatal};
    CHECK_FALSE(fixture.navigation.bake().has_value());
}

TEST_CASE("navigation: a baked mesh's file loads by path, and a file that is not one does not")
{
    const std::shared_ptr<const runtime::baked_navmesh> baked = bake_level(false);
    tests::temporary_directory directory;
    const std::vector<std::byte> bytes = assets::navmesh::write_baked_mesh(baked->mesh);
    const std::filesystem::path file = directory.path() / "level.navmesh";
    REQUIRE(core::os::write_file(file, bytes.data(), bytes.size()));
    const std::string path = core::os::path_to_utf8(file);

    std::string error;
    const std::shared_ptr<const runtime::baked_navmesh> loaded = runtime::load_baked_navmesh(path, nullptr, &error);
    REQUIRE(loaded != nullptr);
    CHECK(loaded->path == path);
    CHECK(loaded->mesh.tiles.size() == baked->mesh.tiles.size());

    const std::filesystem::path garbage = directory.write_file("garbage.navmesh", "not a mesh");
    CHECK(runtime::load_baked_navmesh(core::os::path_to_utf8(garbage), nullptr, &error) == nullptr);
    CHECK(error == "not a baked navigation mesh");
    CHECK(runtime::load_baked_navmesh(path + ".missing", nullptr, &error) == nullptr);
    CHECK_FALSE(error.empty());
}

TEST_CASE("navigation: the same scene bakes to the same bytes, and so does a mesh loaded from its bake")
{
    const std::shared_ptr<const runtime::baked_navmesh> first = bake_level(true);
    const std::shared_ptr<const runtime::baked_navmesh> second = bake_level(true);
    const std::vector<std::byte> bytes = assets::navmesh::write_baked_mesh(first->mesh);
    CHECK(assets::navmesh::write_baked_mesh(second->mesh) == bytes);

    navigation_fixture fixture;
    add_level(fixture, true);
    fixture.build(first);
    REQUIRE(fixture.navigation.tiles_built() == 0);
    const std::optional<assets::navmesh::baked_mesh> again = fixture.navigation.bake();
    REQUIRE(again.has_value());
    CHECK(assets::navmesh::write_baked_mesh(*again) == bytes);
}

TEST_CASE("navigation: a baked mesh in cooked content loads from its cooked file")
{
    const std::shared_ptr<const runtime::baked_navmesh> baked = bake_level(false);
    tests::temporary_directory source;
    const std::vector<std::byte> bytes = assets::navmesh::write_baked_mesh(baked->mesh);
    REQUIRE(core::os::write_file(source.path() / "level.navmesh", bytes.data(), bytes.size()));
    tests::temporary_directory output;
    {
        const tests::scoped_log_level quiet{core::logging::verbosity::fatal};
        REQUIRE(assets::cook_content(source.path(), output.path()).ok());
    }
    assets::asset_database cooked{output.path()};
    {
        const tests::scoped_log_level quiet{core::logging::verbosity::error};
        cooked.scan();
    }
    REQUIRE(cooked.cooked_path_of("level.navmesh").has_value());
    // The cooked content root mounted as the VFS's, as a shipped build's is.
    REQUIRE(core::default_vfs().mount_count() == 0);
    core::default_vfs().mount_directory(output.path());
    std::string error;
    const std::shared_ptr<const runtime::baked_navmesh> loaded =
        runtime::load_baked_navmesh("level.navmesh", &cooked, &error);
    core::default_vfs().unmount_all();
    REQUIRE(loaded != nullptr);
    CHECK(loaded->path == "level.navmesh");
    CHECK(assets::navmesh::write_baked_mesh(loaded->mesh) == bytes);
}

TEST_CASE("navigation: a behaviour tree's move_to walks its agent to a blackboard position and succeeds there")
{
    navigation_fixture fixture;
    fixture.add_ground();
    add_wall_with_door(fixture);
    fixture.build();

    runtime::node& walker = fixture.scene().create_node(core::string_id{"walker"});
    walker.transform.set_position(math::vec3{-5.0f, 0.0f, 0.0f});
    REQUIRE(walker.add_component(runtime::nav_agent_component{}) != nullptr);
    std::string error;
    const std::optional<assets::behavior_tree> tree = assets::parse_behavior_tree(
        R"({"format": "alphaengine.behavior_tree", "version": 1, "blackboard": {"goal": [5, 0, 0]},
            "root": {"type": "task", "task": "move_to", "args": {"key": "goal"}}})",
        "test",
        &error);
    REQUIRE_MESSAGE(tree.has_value(), error);
    auto* brain =
        walker.add_component(runtime::behavior_tree_component{std::make_shared<const assets::behavior_tree>(*tree)});
    REQUIRE(brain != nullptr);
    fixture.step(1);

    runtime::ai::status last = runtime::ai::status::idle;
    for (int frame = 0; frame < 32 * 8 && last != runtime::ai::status::success; ++frame)
    {
        runtime::tick_behavior_trees(fixture.scenes, k_step);
        last = brain->instance()->last_status();
        fixture.step(1);
    }
    CHECK(last == runtime::ai::status::success);
    CHECK(distance_2d(walker.world_position(), math::vec3{5.0f, 0.0f, 0.0f}) < 1.0f);

    // Without a position to go to, it fails; stopping it stops the agent.
    brain->board()->erase("goal");
    runtime::tick_behavior_trees(fixture.scenes, k_step);
    CHECK(brain->instance()->last_status() == runtime::ai::status::failure);
    auto* agent = walker.get_component<runtime::nav_agent_component>();
    brain->board()->set("goal", math::vec3{-5.0f, 0.0f, 0.0f});
    runtime::tick_behavior_trees(fixture.scenes, k_step);
    CHECK(agent->has_destination());
    brain->halt();
    CHECK_FALSE(agent->has_destination());
}

TEST_CASE("navigation: a move_to stopped as another takes over in the same tick leaves the other's destination")
{
    navigation_fixture fixture;
    runtime::node& walker = fixture.scene().create_node(core::string_id{"walker"});
    REQUIRE(walker.add_component(runtime::nav_agent_component{}) != nullptr);
    // A selector that walks to "a" until "alert" is set, then to "b"; the
    // two goals are the same place, as a guard's chase and its search of
    // where it last saw a target that stands still are.
    std::string error;
    const std::optional<assets::behavior_tree> tree = assets::parse_behavior_tree(
        R"({"format": "alphaengine.behavior_tree", "version": 1, "blackboard": {"a": [5, 0, 0], "b": [5, 0, 0]},
            "root": {"type": "selector", "children": [
                {"type": "reactive_sequence", "children": [
                    {"type": "condition", "condition": "is_set", "args": {"key": "alert"}},
                    {"type": "task", "task": "move_to", "args": {"key": "b"}}]},
                {"type": "task", "task": "move_to", "args": {"key": "a"}}]}})",
        "test",
        &error);
    REQUIRE_MESSAGE(tree.has_value(), error);
    auto* brain =
        walker.add_component(runtime::behavior_tree_component{std::make_shared<const assets::behavior_tree>(*tree)});
    REQUIRE(brain != nullptr);
    auto* agent = walker.get_component<runtime::nav_agent_component>();
    runtime::tick_behavior_trees(fixture.scenes, k_step);
    REQUIRE(agent->has_destination());

    brain->board()->set("alert", true);
    runtime::tick_behavior_trees(fixture.scenes, k_step);
    CHECK(agent->has_destination());
    CHECK(distance_2d(agent->destination(), math::vec3{5.0f, 0.0f, 0.0f}) < 1e-4f);

    // Elsewhere: the agent walks to the new goal.
    brain->board()->erase("alert");
    brain->board()->set("a", math::vec3{-5.0f, 0.0f, 0.0f});
    runtime::tick_behavior_trees(fixture.scenes, k_step);
    CHECK(agent->has_destination());
    CHECK(distance_2d(agent->destination(), math::vec3{-5.0f, 0.0f, 0.0f}) < 1e-4f);
}

TEST_CASE("navigation: a second full build takes every tile from the derived data cache, the same tiles")
{
    tests::temporary_directory directory;
    assets::derived_data_cache cache{directory.path() / "ddc"};
    std::optional<assets::navmesh::baked_mesh> first;
    {
        navigation_fixture fixture;
        fixture.navigation.set_derived_data_cache(&cache);
        fixture.add_ground();
        add_wall_with_door(fixture);
        fixture.build();
        CHECK(fixture.navigation.tiles_cached() == 0);
        CHECK(fixture.navigation.tiles_built() > 0);
        first = fixture.navigation.bake();
    }
    REQUIRE(first.has_value());
    CHECK(cache.misses() == first->tiles.size());

    navigation_fixture fixture;
    fixture.navigation.set_derived_data_cache(&cache);
    fixture.add_ground();
    add_wall_with_door(fixture);
    fixture.build();
    CHECK(fixture.navigation.tiles_built() == 0);
    CHECK(fixture.navigation.tiles_cached() == first->tiles.size());
    const std::optional<assets::navmesh::baked_mesh> second = fixture.navigation.bake();
    REQUIRE(second.has_value());
    CHECK(assets::navmesh::write_baked_mesh(*second) == assets::navmesh::write_baked_mesh(*first));
    const std::vector<math::dvec3> path =
        fixture.navigation.find_path(math::vec3{-5.0f, 0.0f, 0.0f}, math::vec3{5.0f, 0.0f, 0.0f});
    CHECK_FALSE(path.empty());

    // Other geometry keys apart: a closed door misses for the tiles it reaches alone.
    navigation_fixture changed;
    changed.navigation.set_derived_data_cache(&cache);
    changed.add_ground();
    add_wall_with_door(changed).set_active(true);
    changed.build();
    CHECK(changed.navigation.tiles_built() > 0);
    CHECK(changed.navigation.tiles_cached() > 0);
}

namespace
{
    // The pillar course at @p offset: a ground of 20 by 20 metres, a pillar
    // in the middle and the navigation mesh's node at the offset, so the mesh
    // is built about the grid point nearest it.
    void build_pillar_course(navigation_fixture& fixture, const math::dvec3& offset)
    {
        fixture.add_box(offset + math::dvec3{0.0, 0.0, -0.5}, math::vec3{10.0f, 10.0f, 0.5f}, "ground");
        fixture.add_box(offset + math::dvec3{0.0, 0.0, 1.0}, math::vec3{1.0f, 3.0f, 1.0f}, "pillar");
        fixture.build(nullptr, {}, offset);
    }

    // The path from one side of the pillar to the other, relative to @p offset.
    std::vector<math::dvec3> pillar_path(navigation_fixture& fixture, const math::dvec3& offset)
    {
        std::vector<math::dvec3> path =
            fixture.navigation.find_path(offset + math::dvec3{-5.0, 0.25, 0.0}, offset + math::dvec3{5.0, 0.25, 0.0});
        for (math::dvec3& point : path)
        {
            point = point - offset;
        }
        return path;
    }
} // namespace

TEST_CASE("navigation: a mesh 100 km from the origin is built about the grid point nearest it")
{
    const math::dvec3 offset{100000.0, -100000.0, 0.0};
    CHECK(runtime::navigation::world::origin_near(math::dvec3{}) == math::dvec3{});
    CHECK(runtime::navigation::world::origin_near(math::dvec3{511.0, -511.0, 40.0}) == math::dvec3{});
    CHECK(runtime::navigation::world::origin_near(offset + math::dvec3{3.0, 4.0, 5.0}) ==
          math::dvec3{100352.0, -100352.0, 0.0});

    navigation_fixture fixture;
    build_pillar_course(fixture, offset);
    CHECK(fixture.navigation.origin() == math::dvec3{100352.0, -100352.0, 0.0});
}

TEST_CASE("navigation: a path 100 km from the origin is the path at the origin")
{
    const math::dvec3 offset{100000.0, -100000.0, 0.0};
    navigation_fixture near;
    build_pillar_course(near, math::dvec3{});
    navigation_fixture far;
    build_pillar_course(far, offset);

    const std::vector<math::dvec3> near_path = pillar_path(near, math::dvec3{});
    const std::vector<math::dvec3> far_path = pillar_path(far, offset);
    REQUIRE(near_path.size() >= 3);
    REQUIRE(far_path.size() == near_path.size());
    for (std::size_t i = 0; i < near_path.size(); ++i)
    {
        CHECK(distance_2d(far_path[i], near_path[i]) < 1e-3);
    }
    // Around the pillar, not through it.
    CHECK(std::any_of(
        far_path.begin(), far_path.end(), [](const math::dvec3& point) { return std::fabs(point.y) > 3.0; }));

    const std::optional<math::dvec3> snapped = far.navigation.nearest_point(offset + math::dvec3{-5.0, 0.0, 0.3});
    REQUIRE(snapped.has_value());
    CHECK(distance_2d(*snapped, offset + math::dvec3{-5.0, 0.0, 0.0}) < 1e-3);
    const std::optional<math::dvec3> hit =
        far.navigation.raycast(offset + math::dvec3{-5.0, 0.0, 0.0}, offset + math::dvec3{5.0, 0.0, 0.0});
    REQUIRE(hit.has_value());
    CHECK(std::fabs(hit->x - (offset.x - 1.0)) < 0.5);
    // Points drawn around a point of the far course lie on it, as those of the near course do.
    const std::vector<math::dvec3> near_points =
        near.navigation.sample_points(math::dvec3{-5.0, 0.0, 0.0}, 3.0f, 16, 7);
    const std::vector<math::dvec3> far_points =
        far.navigation.sample_points(offset + math::dvec3{-5.0, 0.0, 0.0}, 3.0f, 16, 7);
    REQUIRE_FALSE(near_points.empty());
    REQUIRE(far_points.size() == near_points.size());
    for (std::size_t i = 0; i < near_points.size(); ++i)
    {
        CHECK(distance_2d(far_points[i] - offset, near_points[i]) < 1e-3);
    }
}

TEST_CASE("navigation: an agent 100 km from the origin walks to its destination as one at the origin")
{
    const math::dvec3 offset{100000.0, -100000.0, 0.0};
    std::vector<math::dvec3> ends;
    for (const math::dvec3& at : {math::dvec3{}, offset})
    {
        navigation_fixture fixture;
        build_pillar_course(fixture, at);
        runtime::node& walker = fixture.scene().create_node(core::string_id{"walker"});
        walker.transform.set_position(at + math::dvec3{-5.0, 0.25, 0.0});
        auto* agent = walker.add_component(runtime::nav_agent_component{});
        REQUIRE(agent != nullptr);
        fixture.step(1);
        CHECK(agent->on_mesh());
        agent->set_destination(at + math::dvec3{5.0, 0.25, 0.0});
        CHECK(agent->destination() == at + math::dvec3{5.0, 0.25, 0.0});
        fixture.step(32 * 10);
        ends.push_back(walker.world_position() - at);
        CHECK(distance_2d(walker.world_position(), at + math::dvec3{5.0, 0.25, 0.0}) <= agent->radius() + 0.01);
    }
    CHECK(distance_2d(ends[0], ends[1]) < 0.01);
}

namespace
{
    // A wall 4 m high across the ground at x = 0, from one edge to the other, and a navigation volume over it.
    runtime::nav_volume_component* add_walled_sky(navigation_fixture& fixture)
    {
        fixture.add_ground();
        fixture.add_box(math::vec3{0.0f, 0.0f, 2.0f}, math::vec3{0.25f, 10.0f, 2.0f}, "wall");
        runtime::node& sky = fixture.scene().create_node(core::string_id{"sky"});
        sky.transform.set_position(math::vec3{0.0f, 0.0f, 5.0f});
        runtime::nav_volume_component volume;
        volume.set_half_extents(math::vec3{9.0f, 9.0f, 5.0f});
        volume.set_voxel_size(0.5f);
        volume.set_agent_radius(0.4f);
        return sky.add_component(std::move(volume));
    }
} // namespace

TEST_CASE("navigation: a flying path goes over a wall, and a flying agent flies it to its destination")
{
    navigation_fixture fixture;
    runtime::nav_volume_component* volume = add_walled_sky(fixture);
    fixture.step(1);
    REQUIRE(volume->ready());
    CHECK(fixture.navigation.volume_ready());
    CHECK(fixture.navigation.volume_ready(math::dvec3{-5.0, 0.0, 1.0}));
    CHECK_FALSE(fixture.navigation.volume_ready(math::dvec3{50.0, 0.0, 1.0}));

    const math::dvec3 from{-5.0, 0.0, 1.0};
    const math::dvec3 to{5.0, 0.0, 1.0};
    const std::vector<math::dvec3> path = fixture.navigation.find_flying_path(from, to);
    REQUIRE(path.size() >= 3);
    double highest = 0.0;
    for (const math::dvec3& point : path)
    {
        highest = std::max(highest, point.z);
    }
    CHECK(highest > 4.3);
    CHECK(distance_2d(path.back(), to) < 0.01);
    // Into the wall, or out of the volume, there is none.
    CHECK(fixture.navigation.find_flying_path(from, math::dvec3{0.0, 0.0, 2.0}).empty());
    CHECK(fixture.navigation.find_flying_path(math::dvec3{50.0, 0.0, 1.0}, to).empty());

    runtime::node& drone = fixture.scene().create_node(core::string_id{"drone"});
    drone.transform.set_position(from);
    runtime::navigation::agent_settings settings;
    settings.flying = true;
    settings.max_speed = 4.0f;
    auto* agent = drone.add_component(runtime::nav_agent_component{settings});
    fixture.step(1);
    agent->set_destination(to);
    double flown_highest = 0.0;
    for (int i = 0; i < 32 * 10 && !agent->arrived(); ++i)
    {
        fixture.step(1);
        flown_highest = std::max(flown_highest, drone.world_position().z);
        // Never inside the wall, or below the ground.
        CHECK_FALSE((std::fabs(drone.world_position().x) < 0.25 && drone.world_position().z < 4.0));
    }
    CHECK(agent->arrived());
    CHECK_FALSE(agent->on_mesh());
    CHECK(distance_2d(drone.world_position(), to) < 0.5);
    CHECK(flown_highest > 4.3);
    CHECK(math::length(agent->velocity()) == doctest::Approx(0.0f));
}

TEST_CASE("navigation: a navigation volume is built again when a collider in it moves, and takes a bake that matches")
{
    navigation_fixture fixture;
    runtime::nav_volume_component* volume = add_walled_sky(fixture);
    fixture.step(1);
    REQUIRE(volume->ready());
    const std::uint64_t builds = volume->builds();
    fixture.step(3);
    CHECK(volume->builds() == builds);

    // A collider outside the box changes nothing; one moved inside it does.
    fixture.add_box(math::vec3{40.0f, 0.0f, 1.0f}, math::vec3{1.0f, 1.0f, 1.0f}, "far");
    fixture.step(1);
    CHECK(volume->builds() == builds);
    runtime::node& wall = *fixture.scene().find(core::string_id{"wall"});
    wall.transform.set_position(math::vec3{3.0f, 0.0f, 2.0f});
    fixture.step(1);
    CHECK(volume->builds() == builds + 1);
    CHECK_FALSE(volume->built_from_bake());
    CHECK(fixture.navigation.find_flying_path(math::dvec3{-5.0, 0.0, 1.0}, math::dvec3{-1.0, 0.0, 1.0}).size() == 2);

    // The volume baked as it is, then handed back as its bake, is taken in place of building it.
    runtime::node& sky = *fixture.scene().find(core::string_id{"sky"});
    const std::optional<assets::nav_volume::volume> baked = fixture.navigation.bake_volume(sky);
    REQUIRE(baked.has_value());
    const std::vector<std::byte> bytes = assets::nav_volume::write_volume(*baked);
    std::string error;
    std::optional<assets::nav_volume::volume> read = assets::nav_volume::read_volume(bytes, error);
    REQUIRE(read.has_value());
    volume->set_baked(std::make_shared<const runtime::baked_nav_volume>(
        runtime::baked_nav_volume{"navmesh/sky.navvolume", std::move(*read)}));
    fixture.step(1);
    CHECK(volume->built_from_bake());
    CHECK(assets::nav_volume::write_volume(volume->volume()) == bytes);

    // Once the wall moves again, the bake no longer matches and the volume is built.
    const tests::scoped_log_level quiet{core::logging::verbosity::error};
    wall.transform.set_position(math::vec3{-3.0f, 0.0f, 2.0f});
    fixture.step(1);
    CHECK_FALSE(volume->built_from_bake());
}

namespace
{
    // Two cells of a streamed world side by side, west from x = -20 to 0
    // and east from 0 to 20, each 20 m deep about y = 0 and with a ground
    // of its own in a scene of its own; the persistent scene holds the
    // navigation mesh alone.
    struct streamed_fixture : navigation_fixture
    {
        streamed_fixture()
        {
            west = &add_cell("west", -20.0);
            east = &add_cell("east", 0.0);
            navigation.set_cell_provider([this] { return cells; });
        }

        runtime::scene& add_cell(const char* name, double min_x)
        {
            runtime::scene& made = scenes.load(core::string_id{name}, runtime::load_mode::additive);
            runtime::node& ground = made.create_node(core::string_id{"ground"});
            ground.transform.set_position(math::dvec3{min_x + 10.0, 0.0, -0.5});
            ground.add_component(runtime::collider_component::box(math::vec3{10.0f, 10.0f, 0.5f}));
            runtime::navigation::streamed_cell cell;
            cell.name = name;
            cell.min = math::dvec3{min_x, -10.0, -1.0};
            cell.max = math::dvec3{min_x + 20.0, 10.0, 4.0};
            cell.loaded = true;
            cell.scenes = {&made};
            cells.push_back(cell);
            return made;
        }

        // Loads or unloads the cell @p index, as the world streamer would.
        void set_loaded(std::size_t index, bool loaded)
        {
            cells[index].loaded = loaded;
            cells[index].scenes.clear();
            if (loaded)
            {
                cells[index].scenes.push_back(index == 0 ? west : east);
            }
        }

        std::vector<runtime::navigation::streamed_cell> cells;
        runtime::scene* west{nullptr};
        runtime::scene* east{nullptr};
    };
} // namespace

TEST_CASE("navigation: a streamed world's cell brings its tiles as it loads and takes them as it unloads")
{
    streamed_fixture fixture;
    fixture.build();
    const math::dvec3 west{-15.0, 0.0, 0.0};
    const math::dvec3 east{15.0, 0.0, 0.0};
    CHECK(fixture.navigation.tile_loaded(west));
    CHECK(fixture.navigation.tile_loaded(east));
    const std::size_t all_tiles = fixture.navigation.tile_count();

    // A path crosses the border between the cells.
    runtime::navigation::path_result across = fixture.navigation.plan_path(west, east);
    REQUIRE_FALSE(across.points.empty());
    CHECK(across.complete);
    CHECK_FALSE(across.ends_unloaded);
    CHECK(distance_2d(across.points.back(), east) < 0.1);

    // The east cell unloads: its tiles leave the mesh, and a path there ends
    // at the loaded ground nearest it, saying so.
    fixture.set_loaded(1, false);
    fixture.step(1);
    CHECK(fixture.navigation.tile_loaded(west));
    CHECK_FALSE(fixture.navigation.tile_loaded(east));
    CHECK(fixture.navigation.tile_count() < all_tiles);
    CHECK_FALSE(fixture.navigation.nearest_point(east).has_value());
    runtime::navigation::path_result toward = fixture.navigation.plan_path(west, east);
    REQUIRE_FALSE(toward.points.empty());
    CHECK_FALSE(toward.complete);
    CHECK(toward.ends_unloaded);
    CHECK(toward.points.back().x < 1.0);
    CHECK(toward.points.back().x > -2.0);
    CHECK(toward.detailed == toward.points.size());
    CHECK(fixture.navigation.find_path(west, east) == toward.points);

    // It loads again: its tiles return and the path reaches it.
    fixture.set_loaded(1, true);
    fixture.step(1);
    CHECK(fixture.navigation.tile_loaded(east));
    CHECK(fixture.navigation.tile_count() == all_tiles);
    across = fixture.navigation.plan_path(west, east);
    CHECK(across.complete);
    CHECK(distance_2d(across.points.back(), east) < 0.1);
}

TEST_CASE("navigation: a streamed terrain's tiles each bring their ground with their cell, joined across their seam")
{
    // A hilly 40 m terrain centred on the origin, cut into four 20 m tiles on a 20 m grid: the west column's two
    // tiles in one cell, the east column's in the other, each a terrain of its own with a heightfield collider.
    assets::heightmap heights;
    heights.resolution = 41;
    for (std::uint32_t row = 0; row < 41; ++row)
    {
        for (std::uint32_t column = 0; column < 41; ++column)
        {
            const double wave = std::sin(column * 0.3) * std::cos(row * 0.25);
            heights.samples.push_back(static_cast<std::uint16_t>(32768.0 + 5000.0 * wave));
        }
    }
    const math::dvec3 centre{0.0, 0.0, -2.0};
    std::string error;
    const std::optional<assets::terrain_tiling> tiling =
        assets::plan_terrain_tiles(heights, nullptr, 40.0, centre, 20.0, error);
    REQUIRE_MESSAGE(tiling.has_value(), error);
    navigation_fixture fixture;
    std::vector<runtime::navigation::streamed_cell> cells;
    std::vector<runtime::scene*> cell_scenes;
    for (std::uint32_t column = 0; column < 2; ++column)
    {
        runtime::scene& made =
            fixture.scenes.load(core::string_id{column == 0 ? "west" : "east"}, runtime::load_mode::additive);
        for (std::uint32_t row = 0; row < 2; ++row)
        {
            assets::terrain_tile_cut tile = assets::cut_terrain_tile(heights, nullptr, *tiling, centre, column, row);
            runtime::node& ground = made.create_node(core::string_id{"tile"});
            ground.transform.set_position(tile.centre);
            runtime::terrain_component terrain;
            terrain.size = 20.0f;
            terrain.height_scale = 8.0f;
            terrain.joined_edges = tile.joined_edges;
            terrain.set_heightmap(std::move(tile.heights));
            terrain.set_apron(true);
            ground.add_component(std::move(terrain));
            runtime::physics::collider_settings shape;
            shape.shape = runtime::physics::collider_shape::heightfield;
            ground.add_component(runtime::collider_component{shape});
        }
        runtime::navigation::streamed_cell cell;
        cell.name = column == 0 ? "west" : "east";
        cell.min = math::dvec3{column == 0 ? -20.0 : 0.0, -20.0, -4.0};
        cell.max = math::dvec3{column == 0 ? 0.0 : 20.0, 20.0, 8.0};
        cell.loaded = true;
        cell.scenes = {&made};
        cells.push_back(cell);
        cell_scenes.push_back(&made);
    }
    fixture.navigation.set_cell_provider([&cells] { return cells; });
    assets::navmesh::build_settings settings;
    settings.cell_size = 0.5f;
    settings.cell_height = 0.2f;
    fixture.build(nullptr, settings);

    // The whole terrain's surface, which the tiles' together are.
    const assets::terrain_heightfield whole{&heights, 40.0f, 8.0f};
    const auto surface = [&](double x, double y)
    { return centre.z + whole.height(static_cast<float>(x), static_cast<float>(y)); };
    const math::dvec3 west{-14.0, -6.0, surface(-14.0, -6.0)};
    const math::dvec3 east{14.0, 9.0, surface(14.0, 9.0)};
    CHECK(fixture.navigation.tile_loaded(west));
    CHECK(fixture.navigation.tile_loaded(east));
    // A path crosses the seam at x = 0, on the ground all the way.
    runtime::navigation::path_result across = fixture.navigation.plan_path(west, east);
    REQUIRE_FALSE(across.points.empty());
    CHECK(across.complete);
    CHECK(distance_2d(across.points.back(), east) < 0.5);
    for (const math::dvec3& corner : across.points)
    {
        CHECK(std::abs(corner.z - surface(corner.x, corner.y)) < 0.6);
    }
    for (const double y : {-15.0, -5.0, 5.0, 15.0})
    {
        const std::optional<math::dvec3> seam = fixture.navigation.nearest_point(math::dvec3{0.0, y, surface(0.0, y)});
        REQUIRE(seam.has_value());
        CHECK(distance_2d(*seam, math::dvec3{0.0, y, 0.0}) < 0.5);
    }

    // The east cell unloads: its tiles' ground leaves the mesh with it.
    cells[1].loaded = false;
    cells[1].scenes.clear();
    fixture.step(1);
    CHECK(fixture.navigation.tile_loaded(west));
    CHECK_FALSE(fixture.navigation.tile_loaded(east));
    CHECK_FALSE(fixture.navigation.nearest_point(east).has_value());
    // And comes back with it.
    cells[1].loaded = true;
    cells[1].scenes = {cell_scenes[1]};
    fixture.step(2);
    CHECK(fixture.navigation.tile_loaded(east));
    CHECK(fixture.navigation.plan_path(west, east).complete);
}

TEST_CASE("navigation: an agent on a cell that unloads stops, and walks on once it loads again")
{
    streamed_fixture fixture;
    fixture.build();
    runtime::node& walker = fixture.scene().create_node(core::string_id{"walker"});
    walker.transform.set_position(math::dvec3{5.0, -5.0, 0.0});
    auto* agent = walker.add_component(runtime::nav_agent_component{});
    REQUIRE(agent != nullptr);
    fixture.step(1);
    REQUIRE(agent->on_mesh());
    agent->set_destination(math::dvec3{15.0, 5.0, 0.0});
    fixture.step(8);

    fixture.set_loaded(1, false);
    fixture.step(1);
    CHECK_FALSE(agent->on_mesh());
    CHECK(agent->on_unloaded_ground());
    const math::dvec3 stood = walker.world_position();
    fixture.step(32);
    CHECK(distance_2d(walker.world_position(), stood) < 1e-6);
    CHECK_FALSE(agent->arrived());

    fixture.set_loaded(1, true);
    fixture.step(1);
    CHECK(agent->on_mesh());
    CHECK_FALSE(agent->on_unloaded_ground());
    fixture.step(32 * 6);
    CHECK(agent->arrived());
    CHECK(distance_2d(walker.world_position(), math::dvec3{15.0, 5.0, 0.0}) <= agent->radius() + 0.01f);
}

namespace
{
    // Two cells side by side, west from x = -40 to 0 and east from 0 to 40,
    // over a ground of the persistent scene 40 by 20 metres about the
    // origin, which they cover; each cell holds only a crate far from the
    // border between them, so a cell that streams out takes its tiles and
    // changes none of the other's.
    struct crate_fixture : navigation_fixture
    {
        crate_fixture()
        {
            add_ground_box();
            add_cell("west", -40.0);
            add_cell("east", 0.0);
            navigation.set_cell_provider([this] { return cells; });
        }

        void add_ground_box()
        {
            runtime::node& ground = scene().create_node(core::string_id{"ground"});
            ground.transform.set_position(math::dvec3{0.0, 0.0, -0.5});
            ground.add_component(runtime::collider_component::box(math::vec3{20.0f, 10.0f, 0.5f}));
        }

        void add_cell(const char* name, double min_x)
        {
            runtime::scene& made = scenes.load(core::string_id{name}, runtime::load_mode::additive);
            runtime::node& crate = made.create_node(core::string_id{"crate"});
            crate.transform.set_position(math::dvec3{min_x < 0.0 ? -16.0 : 16.0, 8.0, 0.5});
            crate.add_component(runtime::collider_component::box(math::vec3{0.5f, 0.5f, 0.5f}));
            runtime::navigation::streamed_cell cell;
            cell.name = name;
            cell.min = math::dvec3{min_x, -30.0, -1.0};
            cell.max = math::dvec3{min_x + 40.0, 30.0, 4.0};
            cell.loaded = true;
            cell.scenes = {&made};
            cells.push_back(cell);
            cell_scenes.push_back(&made);
        }

        void set_loaded(std::size_t index, bool loaded)
        {
            cells[index].loaded = loaded;
            cells[index].scenes.clear();
            if (loaded)
            {
                cells[index].scenes.push_back(cell_scenes[index]);
            }
        }

        std::vector<runtime::navigation::streamed_cell> cells;
        std::vector<runtime::scene*> cell_scenes;
    };
} // namespace

TEST_CASE("navigation: an agent walking into a cell that unloads goes on to the loaded ground nearest its destination")
{
    crate_fixture fixture;
    fixture.build();
    runtime::node& walker = fixture.scene().create_node(core::string_id{"walker"});
    walker.transform.set_position(math::dvec3{-15.0, -8.0, 0.0});
    auto* agent = walker.add_component(runtime::nav_agent_component{});
    fixture.step(1);
    REQUIRE(agent->on_mesh());
    const math::dvec3 destination{15.0, 8.0, 0.0};
    agent->set_destination(destination);
    fixture.step(16);

    // The east cell goes and nothing of the west cell is built again: the
    // agent, which was walking across the middle, plans again to the loaded
    // ground nearest its destination, on the west cell's edge.
    fixture.set_loaded(1, false);
    const std::uint64_t built = fixture.navigation.tiles_built();
    fixture.step(32 * 10);
    CHECK(fixture.navigation.tiles_built() == built);
    CHECK_FALSE(agent->arrived());
    CHECK(agent->on_mesh());
    const runtime::navigation::path_result rest = fixture.navigation.plan_path(walker.world_position(), destination);
    CHECK(rest.ends_unloaded);
    REQUIRE_FALSE(rest.points.empty());
    CHECK(distance_2d(rest.points.back(), walker.world_position()) < 1.0);
    // There, level with its destination, it stands; an agent whose target
    // the crowd dropped would drift on along the edge.
    CHECK(walker.world_position().x < 1.0);
    CHECK(std::abs(walker.world_position().y - destination.y) < 0.5);
    CHECK(core::math::length(agent->velocity()) < 0.1f);
}

TEST_CASE("navigation: a bake made with a cell out holds that cell's tiles as absent, and a load builds them")
{
    std::shared_ptr<const runtime::baked_navmesh> baked;
    {
        crate_fixture fixture;
        fixture.set_loaded(1, false);
        fixture.build();
        std::optional<assets::navmesh::baked_mesh> made = fixture.navigation.bake();
        REQUIRE(made.has_value());
        CHECK(std::any_of(made->tiles.begin(),
                          made->tiles.end(),
                          [](const assets::navmesh::baked_tile& tile)
                          { return tile.signature == assets::navmesh::absent_tile_signature && tile.data.empty(); }));
        baked = std::make_shared<const runtime::baked_navmesh>(runtime::baked_navmesh{"partial.navmesh", *made});
    }
    // Every cell loaded: the east cell's ground, persistent ground alone,
    // matches what the bake saw, yet it is built and walkable.
    crate_fixture fixture;
    fixture.build(baked);
    CHECK(fixture.navigation.tiles_loaded() > 0);
    CHECK(fixture.navigation.nearest_point(math::dvec3{10.0, -5.0, 0.0}).has_value());
    CHECK(fixture.navigation.plan_path(math::dvec3{-15.0, -5.0, 0.0}, math::dvec3{10.0, -5.0, 0.0}).complete);
}

TEST_CASE("navigation: a bake joins two portals between the same two regions through each region a path within it "
          "takes")
{
    const auto bake_links = [](bool split_west)
    {
        // Two cells 20 m wide and 60 m deep, each with its ground, so the
        // border between them holds several portals.
        navigation_fixture fixture;
        std::vector<runtime::navigation::streamed_cell> cells;
        for (const double min_x : {-20.0, 0.0})
        {
            runtime::scene& made =
                fixture.scenes.load(core::string_id{min_x < 0.0 ? "west" : "east"}, runtime::load_mode::additive);
            runtime::node& ground = made.create_node(core::string_id{"ground"});
            ground.transform.set_position(math::dvec3{min_x + 10.0, 0.0, -0.5});
            ground.add_component(runtime::collider_component::box(math::vec3{10.0f, 30.0f, 0.5f}));
            if (split_west && min_x < 0.0)
            {
                // A wall across the west cell up to the border, so its north
                // and south halves meet only through the east cell.
                runtime::node& wall = made.create_node(core::string_id{"wall"});
                wall.transform.set_position(math::dvec3{-10.0, 0.0, 1.0});
                wall.add_component(runtime::collider_component::box(math::vec3{10.0f, 0.25f, 1.0f}));
            }
            runtime::navigation::streamed_cell cell;
            cell.name = min_x < 0.0 ? "west" : "east";
            cell.min = math::dvec3{min_x, -30.0, -1.0};
            cell.max = math::dvec3{min_x + 20.0, 30.0, 4.0};
            cell.loaded = true;
            cell.scenes = {&made};
            cells.push_back(cell);
        }
        fixture.navigation.set_cell_provider([cells] { return cells; });
        fixture.build();
        std::optional<assets::navmesh::baked_mesh> made = fixture.navigation.bake();
        REQUIRE(made.has_value());
        return made->graph;
    };
    const auto region_of = [](const assets::navmesh::coarse_graph& graph, std::uint32_t cell)
    {
        return static_cast<std::uint32_t>(
            std::find(graph.regions.begin(), graph.regions.end(), std::vector<std::uint32_t>{cell}) -
            graph.regions.begin());
    };
    // The pairs of portals on the border, one north of the middle and one south.
    const auto across = [&](const assets::navmesh::coarse_graph& graph)
    {
        const std::uint32_t west = region_of(graph, 0);
        const std::uint32_t east = region_of(graph, 1);
        const auto on_border = [&](const assets::navmesh::coarse_portal& portal)
        {
            return std::min(portal.from, portal.to) == std::min(west, east) &&
                   std::max(portal.from, portal.to) == std::max(west, east);
        };
        std::vector<std::pair<std::uint32_t, std::uint32_t>> pairs;
        for (std::uint32_t i = 0; i < graph.portals.size(); ++i)
        {
            for (std::uint32_t j = 0; j < graph.portals.size(); ++j)
            {
                if (on_border(graph.portals[i]) && on_border(graph.portals[j]) && graph.portals[i].point.y > 1.0f &&
                    graph.portals[j].point.y < -1.0f)
                {
                    pairs.emplace_back(i, j);
                }
            }
        }
        return pairs;
    };
    const auto linked_through =
        [](const assets::navmesh::coarse_graph& graph, std::uint32_t a, std::uint32_t b, std::uint32_t region)
    {
        return std::any_of(graph.links.begin(),
                           graph.links.end(),
                           [&](const assets::navmesh::coarse_link& link) {
                               return link.region == region &&
                                      ((link.from == a && link.to == b) || (link.from == b && link.to == a));
                           });
    };

    // Ground along the whole border on both sides: each pair is joined
    // through either cell, so either one loaded lets a route walk on.
    const assets::navmesh::coarse_graph open = bake_links(false);
    const std::vector<std::pair<std::uint32_t, std::uint32_t>> open_pairs = across(open);
    REQUIRE_FALSE(open_pairs.empty());
    for (const auto& [north, south] : open_pairs)
    {
        CHECK(linked_through(open, north, south, region_of(open, 0)));
        CHECK(linked_through(open, north, south, region_of(open, 1)));
    }

    // The west cell split by a wall: the pairs are joined through the east alone.
    const assets::navmesh::coarse_graph split = bake_links(true);
    const std::vector<std::pair<std::uint32_t, std::uint32_t>> split_pairs = across(split);
    REQUIRE_FALSE(split_pairs.empty());
    for (const auto& [north, south] : split_pairs)
    {
        CHECK_FALSE(linked_through(split, north, south, region_of(split, 0)));
        CHECK(linked_through(split, north, south, region_of(split, 1)));
    }
}

TEST_CASE("navigation: a coarse link is walked through the region it runs through, not the lower one its portals share")
{
    // Two portals between the same two regions, west and east: one by the
    // east cell's far corner, which the agent reaches, and one in a closed
    // room of the east cell, which only the link through the east cell
    // reaches. The west cell, where the destination is, is out.
    std::optional<assets::navmesh::baked_mesh> made;
    {
        streamed_fixture fixture;
        for (const auto& [x, y, half_x, half_y] : std::array<std::array<float, 4>, 4>{{{2.0f, 6.0f, 0.25f, 3.5f},
                                                                                       {8.0f, 6.0f, 0.25f, 3.5f},
                                                                                       {5.0f, 2.5f, 3.25f, 0.25f},
                                                                                       {5.0f, 9.5f, 3.25f, 0.25f}}})
        {
            runtime::node& wall = fixture.east->create_node(core::string_id{"wall"});
            wall.transform.set_position(math::dvec3{x, y, 1.0});
            wall.add_component(runtime::collider_component::box(math::vec3{half_x, half_y, 1.0f}));
        }
        fixture.build();
        made = fixture.navigation.bake();
        REQUIRE(made.has_value());
    }
    // The graph as the test wants it: regions in the order the cells'
    // tiles make them, ground outside the cells first.
    assets::navmesh::coarse_graph& graph = made->graph;
    graph.cells = {"west", "east"};
    graph.regions = {{}, {0}, {1}};
    graph.portals = {
        assets::navmesh::coarse_portal{.from = 1, .to = 2, .point = math::vec3{18.0f, -8.0f, 0.0f}},
        assets::navmesh::coarse_portal{.from = 1, .to = 2, .point = math::vec3{5.0f, 6.0f, 0.0f}},
    };
    // A cheaper link through the west cell, which is out, and a dearer one
    // through the east cell: the route takes the cheaper, and is walked on
    // through the loaded east.
    graph.links = {assets::navmesh::coarse_link{.from = 0, .to = 1, .region = 1, .cost = 0.5f},
                   assets::navmesh::coarse_link{.from = 0, .to = 1, .region = 2, .cost = 1.0f}};
    const auto baked = std::make_shared<const runtime::baked_navmesh>(runtime::baked_navmesh{"room.navmesh", *made});

    streamed_fixture fixture;
    for (const auto& [x, y, half_x, half_y] : std::array<std::array<float, 4>, 4>{{{2.0f, 6.0f, 0.25f, 3.5f},
                                                                                   {8.0f, 6.0f, 0.25f, 3.5f},
                                                                                   {5.0f, 2.5f, 3.25f, 0.25f},
                                                                                   {5.0f, 9.5f, 3.25f, 0.25f}}})
    {
        runtime::node& wall = fixture.east->create_node(core::string_id{"wall"});
        wall.transform.set_position(math::dvec3{x, y, 1.0});
        wall.add_component(runtime::collider_component::box(math::vec3{half_x, half_y, 1.0f}));
    }
    fixture.set_loaded(0, false);
    fixture.build(baked);
    const runtime::navigation::path_result path =
        fixture.navigation.plan_path(math::dvec3{12.0, -5.0, 0.0}, math::dvec3{-12.0, 5.0, 0.0});
    REQUIRE_FALSE(path.points.empty());
    CHECK(path.ends_unloaded);
    // Both portals are reached through the east cell, which is loaded: past
    // the walk only the destination is left.
    CHECK(path.points.size() - path.detailed == 1);
}

TEST_CASE("navigation: an agent sent onto a cell that is not loaded waits at its edge, and goes on once it loads")
{
    streamed_fixture fixture;
    fixture.set_loaded(1, false);
    fixture.build();
    runtime::node& walker = fixture.scene().create_node(core::string_id{"walker"});
    walker.transform.set_position(math::dvec3{-15.0, 0.0, 0.0});
    auto* agent = walker.add_component(runtime::nav_agent_component{});
    fixture.step(1);
    REQUIRE(agent->on_mesh());
    agent->set_destination(math::dvec3{15.0, 0.0, 0.0});
    fixture.step(32 * 8);
    CHECK_FALSE(agent->arrived());
    CHECK(walker.world_position().x > -1.5);
    CHECK(walker.world_position().x < 0.5);

    fixture.set_loaded(1, true);
    fixture.step(32 * 8);
    CHECK(agent->arrived());
}

TEST_CASE("navigation: a streamed world's bake brings a loading cell's tiles without building them")
{
    std::shared_ptr<const runtime::baked_navmesh> baked;
    {
        streamed_fixture fixture;
        fixture.build();
        std::optional<assets::navmesh::baked_mesh> made = fixture.navigation.bake();
        REQUIRE(made.has_value());
        baked = std::make_shared<const runtime::baked_navmesh>(runtime::baked_navmesh{"world.navmesh", *made});
    }
    streamed_fixture fixture;
    fixture.set_loaded(1, false);
    fixture.build(baked);
    const std::uint64_t built = fixture.navigation.tiles_built();
    const std::uint64_t loaded = fixture.navigation.tiles_loaded();
    CHECK(loaded > 0);

    // The east cell loads: its own tiles come from the bake; only the tiles
    // on the border, baked from both cells, are built again.
    fixture.set_loaded(1, true);
    fixture.step(1);
    CHECK(fixture.navigation.tile_loaded(math::dvec3{15.0, 0.0, 0.0}));
    CHECK(fixture.navigation.tiles_loaded() > loaded);
    const std::uint64_t border = fixture.navigation.tiles_built() - built;
    CHECK(border < fixture.navigation.tiles_loaded() - loaded);
    CHECK(fixture.navigation.plan_path(math::dvec3{-15.0, 0.0, 0.0}, math::dvec3{15.0, 0.0, 0.0}).complete);
}

namespace
{
    // Ten cells of a streamed world in a row, each 20 m wide from x = 0 to
    // 200 and 20 m deep about y = 0, each with a ground of its own, and a
    // wall across the fifth cell's east edge, open only at its north end.
    struct row_fixture : navigation_fixture
    {
        static constexpr int k_cells = 10;

        row_fixture()
        {
            for (int index = 0; index < k_cells; ++index)
            {
                const std::string name = "cell_" + std::to_string(index);
                runtime::scene& made = scenes.load(core::string_id{name.c_str()}, runtime::load_mode::additive);
                runtime::node& ground = made.create_node(core::string_id{"ground"});
                ground.transform.set_position(math::dvec3{index * 20.0 + 10.0, 0.0, -0.5});
                ground.add_component(runtime::collider_component::box(math::vec3{10.0f, 10.0f, 0.5f}));
                if (index == 4)
                {
                    runtime::node& wall = made.create_node(core::string_id{"wall"});
                    wall.transform.set_position(math::dvec3{99.0, -2.0, 1.0});
                    wall.add_component(runtime::collider_component::box(math::vec3{0.5f, 8.0f, 1.0f}));
                }
                runtime::navigation::streamed_cell cell;
                cell.name = name;
                cell.min = math::dvec3{index * 20.0, -10.0, -1.0};
                cell.max = math::dvec3{index * 20.0 + 20.0, 10.0, 4.0};
                cell.loaded = true;
                cell.scenes = {&made};
                cells.push_back(cell);
                cell_scenes.push_back(&made);
            }
            navigation.set_cell_provider([this] { return cells; });
        }

        void set_loaded(std::size_t index, bool loaded)
        {
            cells[index].loaded = loaded;
            cells[index].scenes.clear();
            if (loaded)
            {
                cells[index].scenes.push_back(cell_scenes[index]);
            }
        }

        // Loads the cells from the one before @p x's to the second after it, and unloads the rest.
        void stream_around(double x)
        {
            const int here = static_cast<int>(std::floor(x / 20.0));
            for (int index = 0; index < k_cells; ++index)
            {
                set_loaded(static_cast<std::size_t>(index), index >= here - 1 && index <= here + 2);
            }
        }

        std::vector<runtime::navigation::streamed_cell> cells;
        std::vector<runtime::scene*> cell_scenes;
    };
} // namespace

TEST_CASE("navigation: a streamed world's bake holds a coarse graph of its cells, their portals and their costs")
{
    row_fixture fixture;
    fixture.build();
    const std::optional<assets::navmesh::baked_mesh> baked = fixture.navigation.bake();
    REQUIRE(baked.has_value());
    const assets::navmesh::coarse_graph& graph = baked->graph;
    REQUIRE(graph.cells.size() == 10);
    CHECK(graph.cells.front() == "cell_0");
    // A region per cell, and one for the ground outside them all.
    CHECK(graph.regions.size() == 11);
    // Each cell's region meets the next one's.
    for (std::uint32_t index = 0; index + 1 < 10; ++index)
    {
        const auto region = [&](std::uint32_t cell)
        {
            return static_cast<std::uint32_t>(
                std::find(graph.regions.begin(), graph.regions.end(), std::vector<std::uint32_t>{cell}) -
                graph.regions.begin());
        };
        const std::uint32_t a = std::min(region(index), region(index + 1));
        const std::uint32_t b = std::max(region(index), region(index + 1));
        CHECK_MESSAGE(std::any_of(graph.portals.begin(),
                                  graph.portals.end(),
                                  [&](const assets::navmesh::coarse_portal& portal)
                                  { return portal.from == a && portal.to == b; }),
                      "no portal between cell ",
                      index,
                      " and the next");
    }
    CHECK_FALSE(graph.links.empty());
    for (const assets::navmesh::coarse_link& link : graph.links)
    {
        CHECK(link.cost > 0.0f);
    }
    // The graph is part of the bake's bytes, which a second bake writes again.
    const std::optional<assets::navmesh::baked_mesh> again = fixture.navigation.bake();
    REQUIRE(again.has_value());
    CHECK(assets::navmesh::write_baked_mesh(*again) == assets::navmesh::write_baked_mesh(*baked));

    // Cells streamed out and in again leave the same bake.
    for (std::size_t index = 4; index < 10; ++index)
    {
        fixture.set_loaded(index, false);
    }
    fixture.step(2);
    for (std::size_t index = 4; index < 10; ++index)
    {
        fixture.set_loaded(index, true);
    }
    fixture.step(2);
    const std::optional<assets::navmesh::baked_mesh> streamed = fixture.navigation.bake();
    REQUIRE(streamed.has_value());
    CHECK(assets::navmesh::write_baked_mesh(*streamed) == assets::navmesh::write_baked_mesh(*baked));

    // Baked with a cell out, the bake holds that cell's tiles as absent and no graph.
    fixture.set_loaded(9, false);
    fixture.step(1);
    const std::optional<assets::navmesh::baked_mesh> partial = fixture.navigation.bake();
    REQUIRE(partial.has_value());
    CHECK(partial->graph.empty());
}

TEST_CASE("navigation: a coarse route is walked only as far as the loaded regions reach, not to loaded ground past "
          "one that is out")
{
    std::shared_ptr<const runtime::baked_navmesh> baked;
    {
        row_fixture fixture;
        fixture.build();
        std::optional<assets::navmesh::baked_mesh> made = fixture.navigation.bake();
        REQUIRE(made.has_value());
        baked = std::make_shared<const runtime::baked_navmesh>(runtime::baked_navmesh{"row.navmesh", *made});
    }
    // Loaded: cells 0 to 5 and the eighth, which a second streaming source
    // holds; the seventh between them and the last two are out. The portal
    // into the eighth cell's region lies on its loaded ground, yet no path
    // over the loaded mesh reaches it.
    row_fixture fixture;
    for (const std::size_t index : {std::size_t{6}, std::size_t{8}, std::size_t{9}})
    {
        fixture.set_loaded(index, false);
    }
    fixture.build(baked);
    const runtime::navigation::path_result path =
        fixture.navigation.plan_path(math::dvec3{10.0, 0.0, 0.0}, math::dvec3{190.0, 0.0, 0.0});
    REQUIRE_FALSE(path.points.empty());
    CHECK(path.ends_unloaded);
    REQUIRE(path.detailed >= 1);
    REQUIRE(path.detailed < path.points.size());
    // The walk ends at the crossing into the seventh cell's region, and the
    // coarse part goes on from the next crossing, into the eighth's.
    CHECK(path.points[path.detailed - 1].x < 121.0);
    CHECK(path.points[path.detailed].x > 140.0);
    CHECK(path.points[path.detailed].x < 150.0);
    CHECK(distance_2d(path.points.back(), math::dvec3{190.0, 0.0, 0.0}) < 1e-6);
}

TEST_CASE(
    "navigation: a path across ten cells is planned with three of them loaded and is completed as the rest stream "
    "in")
{
    std::shared_ptr<const runtime::baked_navmesh> baked;
    {
        row_fixture fixture;
        fixture.build();
        std::optional<assets::navmesh::baked_mesh> made = fixture.navigation.bake();
        REQUIRE(made.has_value());
        baked = std::make_shared<const runtime::baked_navmesh>(runtime::baked_navmesh{"row.navmesh", *made});
    }
    row_fixture fixture;
    for (std::size_t index = 3; index < 10; ++index)
    {
        fixture.set_loaded(index, false);
    }
    fixture.build(baked);

    const math::dvec3 from{10.0, 0.0, 0.0};
    const math::dvec3 to{190.0, 0.0, 0.0};
    const runtime::navigation::path_result path = fixture.navigation.plan_path(from, to);
    REQUIRE_FALSE(path.points.empty());
    CHECK(path.ends_unloaded);
    CHECK_FALSE(path.complete);
    // Walked over the three cells loaded, then coarse across the other seven to the destination.
    CHECK(path.detailed >= 2);
    REQUIRE(path.detailed < path.points.size());
    CHECK(path.points[path.detailed - 1].x > 50.0);
    CHECK(path.points[path.detailed - 1].x < 62.0);
    CHECK(path.points.size() - path.detailed >= 6);
    CHECK(distance_2d(path.points.back(), to) < 1e-6);
    for (std::size_t i = path.detailed; i < path.points.size(); ++i)
    {
        CHECK(path.points[i].x > path.points[i - 1].x - 1.0);
    }
    CHECK(fixture.navigation.find_path(from, to) == path.points);

    // An agent sent there walks as far as the loaded cells reach and goes on
    // as the cells ahead of it stream in, around the wall, to arrive.
    runtime::node& walker = fixture.scene().create_node(core::string_id{"walker"});
    walker.transform.set_position(from);
    auto* agent = walker.add_component(runtime::nav_agent_component{});
    fixture.step(1);
    REQUIRE(agent->on_mesh());
    agent->set_destination(to);
    double farthest = from.x;
    for (int second = 0; second < 90 && !agent->arrived(); ++second)
    {
        fixture.stream_around(walker.world_position().x);
        fixture.step(32);
        farthest = std::max(farthest, walker.world_position().x);
    }
    CHECK(agent->arrived());
    CHECK(distance_2d(walker.world_position(), to) <= agent->radius() + 0.01f);
    CHECK(farthest > 180.0);
    CHECK(fixture.navigation.plan_path(walker.world_position(), to).complete);
}
