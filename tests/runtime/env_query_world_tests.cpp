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
        world_fixture()
        {
            physics.init(&events, jobs);
            services.physics = &physics;
            services.navigation = &navigation;
            services.queries = &queries;
            scenes.init();
            owner = &scene().create_node(core::string_id{"agent"});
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
            made.transform.set_position(position);
            made.add_component(runtime::collider_component::box(half_extents));
            return made;
        }

        // A ground of 20 by 20 metres, its top at z = 0, with its navigation mesh built.
        void build_navmesh()
        {
            add_box(math::vec3{0.0f, 0.0f, -0.5f}, math::vec3{10.0f, 10.0f, 0.5f});
            runtime::node& mesh = scene().create_node(core::string_id{"navmesh"});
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
    CHECK(result.candidates > 8);
    CHECK(result.candidates <= 16);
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
    const std::vector<math::vec3> other = fixture.navigation.sample_points(math::vec3{2.0f, -1.0f, 0.0f}, 3.0f, 16, 6);
    CHECK_FALSE(other.empty());
    CHECK_FALSE(other.front() == result.items.front().position);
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
