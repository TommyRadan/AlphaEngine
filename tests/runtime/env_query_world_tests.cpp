// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <assets/env_query.hpp>
#include <core/event_engine.hpp>
#include <core/job_pool.hpp>
#include <core/math/dvec3.hpp>
#include <core/math/vec3.hpp>
#include <rendering_engine/render_world.hpp>
#include <runtime/ai/env_query.hpp>
#include <runtime/components/collider_component.hpp>
#include <runtime/components/navmesh_component.hpp>
#include <runtime/engine_services.hpp>
#include <runtime/navigation/navigation_world.hpp>
#include <runtime/node.hpp>
#include <runtime/physics/physics_world.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_manager.hpp>

// Environment queries over a scene whose services hold a physics world (the
// line-of-sight and overlap tests) and a navigation world (the navmesh
// generator, the projection onto the mesh and the path test), stepped by
// hand as the engine's systems would.

namespace
{
    namespace ai = runtime::ai;
    namespace math = core::math;

    std::shared_ptr<const assets::env_query> parse(const std::string& generator, const std::string& tests)
    {
        std::string error;
        std::optional<assets::env_query> query =
            assets::parse_env_query(R"({"format": "alphaengine.env_query", "version": 1, "generator": )" + generator +
                                        R"(, "tests": )" + tests + R"(, "result": "sorted"})",
                                    "test.envquery.json",
                                    &error);
        REQUIRE_MESSAGE(query.has_value(), error);
        return std::make_shared<const assets::env_query>(std::move(*query));
    }

    struct world_fixture
    {
        // A world whose ground, boxes and querier stand @p at from the world's origin.
        explicit world_fixture(const math::dvec3& at = {}) : offset{at}
        {
            physics.init(&events, jobs);
            services.physics = &physics;
            services.navigation = &navigation;
            services.queries = &queries;
            scenes.init();
            owner = &scene().create_node(core::string_id{"agent"});
            owner->transform.set_position(offset);
        }

        ~world_fixture()
        {
            queries.cancel_all();
            scenes.quit();
            physics.quit();
        }

        world_fixture(const world_fixture&) = delete;
        world_fixture& operator=(const world_fixture&) = delete;

        runtime::scene& scene()
        {
            return scenes.persistent_scene();
        }

        runtime::node& add_box(const math::vec3& position, const math::vec3& half_extents)
        {
            runtime::node& made = scene().create_node(core::string_id{"box"});
            made.transform.set_position(offset + math::dvec3{position});
            made.add_component(runtime::collider_component::box(half_extents));
            return made;
        }

        // A ground of 20 by 20 metres, its top at z = 0, with its navigation mesh built.
        void build_navmesh()
        {
            add_box(math::vec3{0.0f, 0.0f, -0.5f}, math::vec3{10.0f, 10.0f, 0.5f});
            runtime::node& mesh = scene().create_node(core::string_id{"navmesh"});
            mesh.transform.set_position(offset);
            mesh.add_component(runtime::navmesh_component{assets::navmesh::build_settings{}});
            settle();
            navigation.update(0.0f);
            REQUIRE(navigation.ready());
        }

        // The scene settled and the bodies in the physics world.
        void settle()
        {
            scenes.apply_deferred();
            scenes.propagate_transforms();
            physics.step(1.0 / 64.0);
        }

        ai::query_result run(std::shared_ptr<const assets::env_query> query)
        {
            ai::query_request request;
            request.query = std::move(query);
            request.owner = owner;
            return queries.run_now(std::move(request));
        }

        core::event_bus events;
        core::job_pool jobs;
        runtime::physics::world physics;
        runtime::navigation::world navigation;
        ai::query_system queries;
        runtime::engine_services services;
        rendering_engine::render_world world;
        runtime::scene_manager scenes{world, &services};
        runtime::node* owner{nullptr};
        math::dvec3 offset{};
    };

    bool has_point(const ai::query_result& result, const math::vec3& point)
    {
        return std::any_of(result.items.begin(),
                           result.items.end(),
                           [&](const ai::query_item& item) { return math::length(item.position - point) < 1e-3f; });
    }

    const std::string k_four_points = R"({"type": "rings", "radius": 6, "rings": 1, "points_per_ring": 4})";
} // namespace

TEST_CASE("env query: a line of sight drops the candidates behind a wall, and its inverse keeps them alone")
{
    world_fixture fixture;
    fixture.add_box(math::vec3{3.0f, 0.0f, 1.5f}, math::vec3{0.25f, 2.0f, 2.0f});
    fixture.settle();

    const ai::query_result seen = fixture.run(parse(k_four_points, R"([{"type": "line_of_sight", "filter": true}])"));
    REQUIRE(seen.candidates == 4);
    CHECK(seen.items.size() == 3);
    CHECK_FALSE(has_point(seen, math::vec3{6.0f, 0.0f, 0.0f}));
    CHECK(has_point(seen, math::vec3{-6.0f, 0.0f, 0.0f}));

    const ai::query_result hidden =
        fixture.run(parse(k_four_points, R"([{"type": "line_of_sight", "filter": false}])"));
    REQUIRE(hidden.items.size() == 1);
    CHECK(has_point(hidden, math::vec3{6.0f, 0.0f, 0.0f}));
}

TEST_CASE("env query: an overlap test drops the candidates whose sphere touches a body")
{
    world_fixture fixture;
    fixture.add_box(math::vec3{0.0f, 6.0f, 1.0f}, math::vec3{0.5f, 0.5f, 1.0f});
    fixture.settle();
    const ai::query_result free =
        fixture.run(parse(k_four_points, R"([{"type": "overlap", "radius": 0.4, "filter": false}])"));
    CHECK(free.items.size() == 3);
    CHECK_FALSE(has_point(free, math::vec3{0.0f, 6.0f, 0.0f}));
}

TEST_CASE("env query: the navmesh generator draws points of the mesh within its radius, the same for the same seed")
{
    world_fixture fixture;
    fixture.build_navmesh();
    fixture.owner->transform.set_position(math::vec3{2.0f, -1.0f, 0.0f});
    fixture.settle();
    const auto query = parse(R"({"type": "navmesh", "radius": 3, "count": 16, "seed": 5})",
                             R"([{"type": "distance", "filter": {"max": 3.01}}])");
    const ai::query_result result = fixture.run(query);
    CHECK(result.candidates == 16);
    CHECK(result.items.size() == result.candidates);
    for (const ai::query_item& item : result.items)
    {
        CHECK(std::hypot(item.position.x - 2.0f, item.position.y + 1.0f) <= 3.0f);
        const std::optional<math::vec3> on_mesh = fixture.navigation.nearest_point(item.position);
        REQUIRE(on_mesh.has_value());
        CHECK(math::length(*on_mesh - item.position) < 0.05f);
    }

    const ai::query_result again = fixture.run(query);
    REQUIRE(again.items.size() == result.items.size());
    for (std::size_t i = 0; i < again.items.size(); ++i)
    {
        CHECK(again.items[i].position == result.items[i].position);
    }
    const std::vector<math::dvec3> other = fixture.navigation.sample_points(math::vec3{2.0f, -1.0f, 0.0f}, 3.0f, 16, 6);
    CHECK_FALSE(other.empty());
    CHECK_FALSE(math::vec3{other.front()} == result.items.front().position);
}

TEST_CASE("env query: a small circle over a large polygon of the mesh gets every point it asks for")
{
    world_fixture fixture;
    fixture.build_navmesh();
    // The open ground's polygons span metres; the circle is a few dozen centimetres.
    for (std::uint32_t seed = 1; seed <= 8; ++seed)
    {
        const math::dvec3 center{-3.0 + static_cast<double>(seed), -2.0, 0.0};
        const std::vector<math::dvec3> points = fixture.navigation.sample_points(center, 0.5f, 12, seed);
        CHECK(points.size() == 12);
        for (const math::dvec3& point : points)
        {
            CHECK(std::hypot(point.x - center.x, point.y - center.y) <= 0.5);
        }
    }
    // A circle past the mesh's edge gets only its points on the mesh.
    const std::vector<math::dvec3> edge = fixture.navigation.sample_points(math::dvec3{9.0, 0.0, 0.0}, 3.0f, 32, 3);
    CHECK_FALSE(edge.empty());
    for (const math::dvec3& point : edge)
    {
        CHECK(point.x < 10.0);
    }
}

TEST_CASE("env query: a grid projected onto the mesh drops the points off it")
{
    world_fixture fixture;
    fixture.build_navmesh();
    REQUIRE(fixture.navigation.query_extents().x < 4.0f);
    // Points at -16, -8, 0, 8 and 16 each way: those at 16 lie 6 m off the ground.
    const ai::query_result result =
        fixture.run(parse(R"({"type": "grid", "extent": 16, "spacing": 8, "project_to_navmesh": true})",
                          R"([{"type": "distance", "score": {}}])"));
    CHECK(result.candidates == 9);
    for (const ai::query_item& item : result.items)
    {
        CHECK(std::abs(item.position.x) < 10.0f);
        CHECK(std::abs(item.position.y) < 10.0f);
    }
}

TEST_CASE("env query: a path test drops what the mesh cannot reach and scores the path's length")
{
    world_fixture fixture;
    // A pen of four walls around (6, 6): its floor is an island of the mesh.
    fixture.add_box(math::vec3{6.0f, 4.5f, 1.0f}, math::vec3{1.75f, 0.25f, 1.0f});
    fixture.add_box(math::vec3{6.0f, 7.5f, 1.0f}, math::vec3{1.75f, 0.25f, 1.0f});
    fixture.add_box(math::vec3{4.5f, 6.0f, 1.0f}, math::vec3{0.25f, 1.75f, 1.0f});
    fixture.add_box(math::vec3{7.5f, 6.0f, 1.0f}, math::vec3{0.25f, 1.75f, 1.0f});
    fixture.build_navmesh();
    const ai::query_result result = fixture.run(
        parse(R"({"type": "grid", "extent": 6, "spacing": 6})", R"([{"type": "path", "score": {"prefer": "low"}}])"));
    REQUIRE(result.candidates == 9);
    CHECK(result.items.size() == 8);
    CHECK_FALSE(has_point(result, math::vec3{6.0f, 6.0f, 0.0f}));
    // The querier's own point is the shortest walk.
    CHECK(math::length(result.items.front().position) < 0.5f);
    CHECK(result.items.front().score == doctest::Approx(1.0f));
}

TEST_CASE("env query: a query 100 km from the origin answers as one at it")
{
    // The pen of the path test with a wall the line of sight meets, at the origin and 100 km out.
    const auto answer = [](const math::dvec3& at)
    {
        world_fixture fixture{at};
        fixture.add_box(math::vec3{6.0f, 4.5f, 1.0f}, math::vec3{1.75f, 0.25f, 1.0f});
        fixture.add_box(math::vec3{6.0f, 7.5f, 1.0f}, math::vec3{1.75f, 0.25f, 1.0f});
        fixture.add_box(math::vec3{4.5f, 6.0f, 1.0f}, math::vec3{0.25f, 1.75f, 1.0f});
        fixture.add_box(math::vec3{7.5f, 6.0f, 1.0f}, math::vec3{0.25f, 1.75f, 1.0f});
        fixture.add_box(math::vec3{-3.0f, 0.0f, 1.5f}, math::vec3{0.25f, 2.0f, 2.0f});
        fixture.build_navmesh();
        ai::query_result result = fixture.run(parse(R"({"type": "grid", "extent": 6, "spacing": 3})",
                                                    R"([{"type": "line_of_sight", "filter": true},
                                                        {"type": "path", "score": {"prefer": "low"}}])"));
        for (ai::query_item& item : result.items)
        {
            item.position = item.position - at;
        }
        return result;
    };
    const ai::query_result near = answer(math::dvec3{});
    const ai::query_result far = answer(math::dvec3{100000.37, -100000.81, 0.0});
    REQUIRE(near.candidates == 25);
    CHECK(far.candidates == near.candidates);
    REQUIRE(near.items.size() > 4);
    REQUIRE(near.items.size() < 25);
    REQUIRE(far.items.size() == near.items.size());
    // Items of equal score come in no set order: compare them by place.
    const auto by_place = [](std::vector<ai::query_item> items)
    {
        std::sort(items.begin(),
                  items.end(),
                  [](const ai::query_item& a, const ai::query_item& b)
                  {
                      return std::lround(a.position.x) != std::lround(b.position.x)
                                 ? std::lround(a.position.x) < std::lround(b.position.x)
                                 : std::lround(a.position.y) < std::lround(b.position.y);
                  });
        return items;
    };
    const std::vector<ai::query_item> near_items = by_place(near.items);
    const std::vector<ai::query_item> far_items = by_place(far.items);
    for (std::size_t i = 0; i < near_items.size(); ++i)
    {
        CHECK(math::length(math::vec3{far_items[i].position - near_items[i].position}) < 1e-3f);
        CHECK(far_items[i].score == doctest::Approx(near_items[i].score).epsilon(1e-4));
    }
}
