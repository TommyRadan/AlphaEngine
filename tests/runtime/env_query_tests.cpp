// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cmath>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <assets/behavior_tree.hpp>
#include <assets/env_query.hpp>
#include <core/log.hpp>
#include <core/math/math.hpp>
#include <core/math/vec3.hpp>
#include <rendering_engine/render_world.hpp>
#include <runtime/ai/behavior_tree.hpp>
#include <runtime/ai/blackboard.hpp>
#include <runtime/ai/env_query.hpp>
#include <runtime/components/behavior_tree_component.hpp>
#include <runtime/engine_services.hpp>
#include <runtime/node.hpp>
#include <runtime/reflection.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_manager.hpp>
#include <tests/support/test_support.hpp>

// Environment queries over a scene of their own, with no physics or
// navigation: the generators that need neither, the distance and direction
// tests, the scoring, the budget, the cancelling and the run_query task.
// The tests that need the physics world and the navigation mesh are in
// env_query_world_tests.cpp.

namespace
{
    namespace ai = runtime::ai;
    namespace math = core::math;

    // A marker the nodes generator looks for.
    struct query_marker_component
    {
        int value{0};
    };

    std::shared_ptr<const assets::env_query> parse(const std::string& text)
    {
        std::string error;
        std::optional<assets::env_query> query = assets::parse_env_query(text, "test.envquery.json", &error);
        REQUIRE_MESSAGE(query.has_value(), error);
        return std::make_shared<const assets::env_query>(std::move(*query));
    }

    std::string query_text(const std::string& generator, const std::string& tests, const std::string& result = "sorted")
    {
        return R"({"format": "alphaengine.env_query", "version": 1, "generator": )" + generator + R"(, "tests": )" +
               tests + R"(, "result": ")" + result + R"("})";
    }

    struct query_fixture
    {
        query_fixture()
        {
            services.queries = &queries;
            scenes.init();
            owner = &scene().create_node(core::string_id{"agent"});
            owner->transform.set_position(math::vec3{1.0f, 2.0f, 0.0f});
            scenes.propagate_transforms();
        }

        ~query_fixture()
        {
            queries.cancel_all();
            scenes.quit();
        }

        query_fixture(const query_fixture&) = delete;
        query_fixture& operator=(const query_fixture&) = delete;

        runtime::scene& scene()
        {
            return scenes.persistent_scene();
        }

        ai::query_request request(std::shared_ptr<const assets::env_query> query)
        {
            ai::query_request made;
            made.query = std::move(query);
            made.owner = owner;
            return made;
        }

        ai::query_system queries;
        runtime::engine_services services;
        rendering_engine::render_world world;
        runtime::scene_manager scenes{world, &services};
        runtime::node* owner{nullptr};
    };

    bool near(const math::vec3& a, const math::vec3& b)
    {
        return math::length(a - b) < 1e-4f;
    }
} // namespace

REFLECT_TYPES()
{
    registry.register_component<query_marker_component>("test_query_marker")
        .field("value", &query_marker_component::value);
}

TEST_CASE("env query: a grid makes its points around the querier, row by row")
{
    query_fixture fixture;
    const ai::query_result result = fixture.queries.run_now(fixture.request(parse(query_text(
        R"({"type": "grid", "extent": 2.5, "spacing": 1})", R"([{"type": "distance", "filter": {"max": 100}}])"))));
    // floor(2.5 / 1) = 2 steps each way: a 5 by 5 grid around (1, 2, 0).
    REQUIRE(result.candidates == 25);
    REQUIRE(result.items.size() == 25);
    CHECK(near(result.items[0].position, math::vec3{-1.0f, 0.0f, 0.0f}));
    CHECK(near(result.items[1].position, math::vec3{0.0f, 0.0f, 0.0f}));
    CHECK(near(result.items[5].position, math::vec3{-1.0f, 1.0f, 0.0f}));
    CHECK(near(result.items[12].position, math::vec3{1.0f, 2.0f, 0.0f}));
    CHECK(near(result.items[24].position, math::vec3{3.0f, 4.0f, 0.0f}));
    // With no scoring test every score is 0 and the order is the generator's.
    CHECK(result.items[24].score == 0.0f);
}

TEST_CASE("env query: rings make their circles out to the radius, each of its points")
{
    query_fixture fixture;
    const ai::query_result result = fixture.queries.run_now(
        fixture.request(parse(query_text(R"({"type": "rings", "radius": 4, "rings": 2, "points_per_ring": 4})",
                                         R"([{"type": "distance", "filter": {"min": 0}}])"))));
    REQUIRE(result.items.size() == 8);
    const math::vec3 at{1.0f, 2.0f, 0.0f};
    CHECK(near(result.items[0].position, at + math::vec3{2.0f, 0.0f, 0.0f}));
    CHECK(near(result.items[1].position, at + math::vec3{0.0f, 2.0f, 0.0f}));
    CHECK(near(result.items[2].position, at + math::vec3{-2.0f, 0.0f, 0.0f}));
    CHECK(near(result.items[3].position, at + math::vec3{0.0f, -2.0f, 0.0f}));
    CHECK(near(result.items[4].position, at + math::vec3{4.0f, 0.0f, 0.0f}));
    CHECK(near(result.items[7].position, at + math::vec3{0.0f, -4.0f, 0.0f}));
}

TEST_CASE("env query: the nodes generator finds the active nodes with the component within its radius")
{
    query_fixture fixture;
    runtime::node& near_one = fixture.scene().create_node(core::string_id{"near"});
    near_one.transform.set_position(math::vec3{3.0f, 2.0f, 0.0f});
    near_one.add_component(query_marker_component{});
    runtime::node& far_one = fixture.scene().create_node(core::string_id{"far"});
    far_one.transform.set_position(math::vec3{30.0f, 2.0f, 0.0f});
    far_one.add_component(query_marker_component{});
    runtime::node& off = fixture.scene().create_node(core::string_id{"off"});
    off.transform.set_position(math::vec3{2.0f, 2.0f, 0.0f});
    off.add_component(query_marker_component{});
    off.set_active(false);
    runtime::node& child = fixture.scene().create_node(core::string_id{"child"}, &near_one);
    child.transform.set_position(math::vec3{0.0f, 1.0f, 0.0f});
    child.add_component(query_marker_component{});
    fixture.scene().create_node(core::string_id{"plain"});
    // The querier carries one too, and is no candidate of its own.
    fixture.owner->add_component(query_marker_component{});
    fixture.scenes.propagate_transforms();

    const ai::query_result result = fixture.queries.run_now(
        fixture.request(parse(query_text(R"({"type": "nodes", "component": "test_query_marker", "radius": 10})",
                                         R"([{"type": "distance", "score": {"prefer": "low"}}])"))));
    REQUIRE(result.items.size() == 2);
    CHECK(result.items[0].node.get() == &near_one);
    CHECK(result.items[1].node.get() == &child);
    CHECK(near(result.items[1].position, math::vec3{3.0f, 3.0f, 0.0f}));

    // A component nothing registers makes nothing.
    const ai::query_result none = fixture.queries.run_now(fixture.request(parse(query_text(
        R"({"type": "nodes", "component": "no_such_component"})", R"([{"type": "distance", "score": {}}])"))));
    CHECK(none.candidates == 0);
    CHECK(none.items.empty());
}

TEST_CASE("env query: scores are the weighted sums of the normalised values, as worked out by hand")
{
    query_fixture fixture;
    // Four points 2 m around (1, 2, 0) at 0, 90, 180 and 270 degrees; the
    // querier faces +X; the target context stands at (5, 2, 0).
    ai::query_request request = fixture.request(
        parse(query_text(R"({"type": "rings", "radius": 2, "rings": 1, "points_per_ring": 4})",
                         R"([{"type": "distance", "to": "target", "score": {"weight": 2, "prefer": "low"}},
            {"type": "direction", "score": {"weight": 1}},
            {"type": "distance", "score": {"weight": 0.5, "normalize": "fixed", "min": 0, "max": 4}}])")));
    request.contexts["target"] = ai::query_context{math::vec3{5.0f, 2.0f, 0.0f}};
    const ai::query_result result = fixture.queries.run_now(std::move(request));
    REQUIRE(result.items.size() == 4);

    // Distances to the target: (3,2) 2, (1,4) sqrt(20), (-1,2) 6, (1,0) sqrt(20);
    // range 2..6, preferring low: 1, (6 - sqrt(20)) / 4, 0, the same.
    // Directions: 1, 0, -1, 0; range -1..1: 1, 0.5, 0, 0.5.
    // Distance from the querier: 2 for each, fixed 0..4: 0.5.
    const float side = (6.0f - std::sqrt(20.0f)) / 4.0f;
    const float expected_front = 2.0f * 1.0f + 1.0f + 0.5f * 0.5f;
    const float expected_side = 2.0f * side + 0.5f + 0.5f * 0.5f;
    const float expected_back = 0.0f + 0.0f + 0.5f * 0.5f;
    CHECK(near(result.items[0].position, math::vec3{3.0f, 2.0f, 0.0f}));
    CHECK(result.items[0].score == doctest::Approx(expected_front));
    // The two sides tie and keep their generated order.
    CHECK(near(result.items[1].position, math::vec3{1.0f, 4.0f, 0.0f}));
    CHECK(result.items[1].score == doctest::Approx(expected_side));
    CHECK(near(result.items[2].position, math::vec3{1.0f, 0.0f, 0.0f}));
    CHECK(result.items[2].score == doctest::Approx(expected_side));
    CHECK(near(result.items[3].position, math::vec3{-1.0f, 2.0f, 0.0f}));
    CHECK(result.items[3].score == doctest::Approx(expected_back));

    // A "best" query answers the first of them alone.
    ai::query_request best =
        fixture.request(parse(query_text(R"({"type": "rings", "radius": 2, "rings": 1, "points_per_ring": 4})",
                                         R"([{"type": "direction", "toward": "target", "score": {"prefer": "low"}}])",
                                         "best")));
    best.contexts["target"] = ai::query_context{math::vec3{5.0f, 2.0f, 0.0f}};
    const ai::query_result away = fixture.queries.run_now(std::move(best));
    REQUIRE(away.items.size() == 1);
    CHECK(near(away.items[0].position, math::vec3{-1.0f, 2.0f, 0.0f}));
}

TEST_CASE("env query: a filter drops the candidates outside its range before they are scored")
{
    query_fixture fixture;
    const ai::query_result result = fixture.queries.run_now(fixture.request(
        parse(query_text(R"({"type": "rings", "radius": 6, "rings": 3, "points_per_ring": 6})",
                         R"([{"type": "distance", "filter": {"min": 3, "max": 5}, "score": {"prefer": "low"}}])"))));
    // Only the middle ring, 4 m out, stands; every one of its points ties at 1.
    REQUIRE(result.items.size() == 6);
    for (const ai::query_item& item : result.items)
    {
        CHECK(math::length(item.position - math::vec3{1.0f, 2.0f, 0.0f}) == doctest::Approx(4.0f));
        CHECK(item.score == doctest::Approx(1.0f));
    }
}

TEST_CASE("env query: a query spread over updates under a budget answers what it answers run at once")
{
    query_fixture fixture;
    const auto query = parse(query_text(R"({"type": "grid", "extent": 4, "spacing": 1})",
                                        R"([{"type": "distance", "filter": {"max": 3.5}, "score": {"prefer": "low"}},
            {"type": "direction", "score": {"weight": 0.25}}])"));
    const ai::query_result at_once = fixture.queries.run_now(fixture.request(query));

    fixture.queries.set_tests_per_update(7);
    std::optional<ai::query_result> spread;
    const ai::query_id id =
        fixture.queries.run(fixture.request(query), [&spread](const ai::query_result& result) { spread = result; });
    REQUIRE(id != 0);
    CHECK(fixture.queries.running(id));
    int updates = 0;
    while (!spread.has_value() && updates < 1000)
    {
        fixture.queries.update();
        ++updates;
    }
    REQUIRE(spread.has_value());
    CHECK_FALSE(fixture.queries.running(id));
    CHECK(fixture.queries.active() == 0);
    // 81 candidates, each tested once, and those within 3.5 m tested again.
    CHECK(updates > 10);
    CHECK(spread->updates == static_cast<std::size_t>(updates));
    CHECK(spread->tests_run == at_once.tests_run);
    REQUIRE(spread->items.size() == at_once.items.size());
    for (std::size_t i = 0; i < spread->items.size(); ++i)
    {
        CHECK(spread->items[i].position == at_once.items[i].position);
        CHECK(spread->items[i].score == at_once.items[i].score);
    }
}

TEST_CASE("env query: a query is dropped without its callback when its owner is destroyed, or cancelled")
{
    query_fixture fixture;
    fixture.queries.set_tests_per_update(1);
    const auto query =
        parse(query_text(R"({"type": "grid", "extent": 2, "spacing": 1})", R"([{"type": "distance", "score": {}}])"));
    int called = 0;
    const ai::query_id first =
        fixture.queries.run(fixture.request(query), [&called](const ai::query_result&) { ++called; });
    fixture.queries.update();
    CHECK(fixture.queries.running(first));

    fixture.scene().destroy_node(*fixture.owner);
    fixture.scenes.apply_deferred();
    fixture.owner = nullptr;
    fixture.queries.update();
    CHECK_FALSE(fixture.queries.running(first));
    CHECK(fixture.queries.active() == 0);
    CHECK(called == 0);

    fixture.owner = &fixture.scene().create_node(core::string_id{"another"});
    const ai::query_id second =
        fixture.queries.run(fixture.request(query), [&called](const ai::query_result&) { ++called; });
    CHECK(fixture.queries.cancel(second));
    CHECK_FALSE(fixture.queries.cancel(second));
    for (int i = 0; i < 100; ++i)
    {
        fixture.queries.update();
    }
    CHECK(called == 0);
}

TEST_CASE("env query: a context comes from the querier's blackboard, and one that resolves to nothing stops the query")
{
    query_fixture fixture;
    std::string error;
    const std::optional<assets::behavior_tree> tree = assets::parse_behavior_tree(
        R"({"format": "alphaengine.behavior_tree", "version": 1, "blackboard": {"spot": [10, 0, 0]},
            "root": {"type": "wait", "seconds": 100}})",
        "test",
        &error);
    REQUIRE(tree.has_value());
    fixture.owner->add_component(
        runtime::behavior_tree_component{std::make_shared<const assets::behavior_tree>(*tree)});
    const ai::query_result result = fixture.queries.run_now(
        fixture.request(parse(query_text(R"({"type": "grid", "around": "spot", "extent": 0, "spacing": 1})",
                                         R"([{"type": "distance", "score": {}}])"))));
    REQUIRE(result.items.size() == 1);
    CHECK(near(result.items[0].position, math::vec3{10.0f, 0.0f, 0.0f}));

    const tests::scoped_log_level quiet{core::logging::verbosity::fatal};
    const ai::query_id missing = fixture.queries.run(
        fixture.request(parse(query_text(R"({"type": "grid", "around": "nowhere", "extent": 0, "spacing": 1})",
                                         R"([{"type": "distance", "score": {}}])"))),
        [](const ai::query_result&) {});
    CHECK(missing == 0);
    CHECK(fixture.queries.active() == 0);
}

TEST_CASE("env query: the run_query task writes the best candidate to its key and fails when there is none")
{
    query_fixture fixture;
    const tests::temporary_directory directory;
    const std::filesystem::path file =
        directory.write_file("ahead.envquery.json",
                             query_text(R"({"type": "rings", "radius": 2, "rings": 1, "points_per_ring": 4})",
                                        R"([{"type": "direction", "score": {}}])",
                                        "best"));
    const std::filesystem::path empty_file =
        directory.write_file("none.envquery.json",
                             query_text(R"({"type": "rings", "radius": 2, "rings": 1, "points_per_ring": 4})",
                                        R"([{"type": "distance", "filter": {"max": 1}}])",
                                        "best"));
    const std::string root = R"({"type": "sequence", "children": [
        {"type": "task", "task": "run_query", "args": {"query": ")" +
                             file.generic_string() + R"(", "key": "spot"}},
        {"type": "task", "task": "run_query", "args": {"query": ")" +
                             empty_file.generic_string() + R"(", "key": "nothing"}}]})";
    std::string error;
    const std::optional<assets::behavior_tree> tree = assets::parse_behavior_tree(
        R"({"format": "alphaengine.behavior_tree", "version": 1, "root": )" + root + "}", "test", &error);
    REQUIRE_MESSAGE(tree.has_value(), error);
    ai::tree_instance instance{std::make_shared<const assets::behavior_tree>(*tree)};

    CHECK(instance.tick(*fixture.owner, &fixture.services, 0.1f) == ai::status::running);
    CHECK(fixture.queries.active() == 1);
    fixture.queries.update();
    // The first query answered; the second starts on the next tick and finds nothing.
    CHECK(instance.tick(*fixture.owner, &fixture.services, 0.1f) == ai::status::running);
    REQUIRE(instance.board().get_position("spot").has_value());
    CHECK(near(*instance.board().get_position("spot"), math::vec3{3.0f, 2.0f, 0.0f}));
    fixture.queries.update();
    CHECK(instance.tick(*fixture.owner, &fixture.services, 0.1f) == ai::status::failure);
    CHECK_FALSE(instance.board().has("nothing"));

    // Halting the tree while a query runs cancels it.
    CHECK(instance.tick(*fixture.owner, &fixture.services, 0.1f) == ai::status::running);
    CHECK(fixture.queries.active() == 1);
    instance.halt(*fixture.owner, &fixture.services);
    CHECK(fixture.queries.active() == 0);
}
