// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cmath>
#include <optional>
#include <string>
#include <vector>

#include <core/math/vec3.hpp>
#include <rendering_engine/render_world.hpp>
#include <runtime/components/behavior_tree_component.hpp>
#include <runtime/components/crowd_agent_component.hpp>
#include <runtime/crowd/crowd_world.hpp>
#include <runtime/engine_services.hpp>
#include <runtime/node.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_manager.hpp>
#include <tests/support/test_support.hpp>

namespace
{
    using core::math::dvec3;
    using runtime::crowd::agent_handle;
    using runtime::crowd::agent_view;
    using runtime::crowd::archetype;
    using runtime::crowd::crowd_world;
    using runtime::crowd::detail_level;
    using runtime::crowd::lane_desc;

    archetype walker()
    {
        archetype kind;
        kind.name = "walker";
        kind.radius = 0.3f;
        kind.max_speed = 2.0f;
        kind.max_acceleration = 4.0f;
        kind.arrival_radius = 0.25f;
        return kind;
    }

    // The scenes a crowd promotes its agents into.
    struct promotion_fixture
    {
        promotion_fixture()
        {
            services.scenes = &scenes;
            scenes.init();
            crowds.set_services(&services);
        }

        ~promotion_fixture()
        {
            crowds.clear();
            scenes.quit();
        }

        promotion_fixture(const promotion_fixture&) = delete;
        promotion_fixture& operator=(const promotion_fixture&) = delete;

        // Applies the scenes' deferred commands, as the engine does after its update.
        void settle()
        {
            scenes.apply_deferred();
            scenes.propagate_transforms();
        }

        runtime::engine_services services;
        rendering_engine::render_world world;
        runtime::scene_manager scenes{world, &services};
        crowd_world crowds;
    };
} // namespace

TEST_CASE("crowd: each level of detail moves at its rate, set by the distance to the nearest viewer")
{
    crowd_world crowds;
    const auto kind = crowds.add_archetype(walker());
    crowds.set_viewers({dvec3{0.0, 0.0, 0.0}});
    std::vector<agent_handle> near;
    std::vector<agent_handle> middle;
    std::vector<agent_handle> far;
    for (int index = 0; index < 5; ++index)
    {
        const double y = static_cast<double>(index) * 2.0;
        near.push_back(crowds.spawn(kind, dvec3{5.0, y, 0.0}));
        middle.push_back(crowds.spawn(kind, dvec3{60.0, y, 0.0}));
        far.push_back(crowds.spawn(kind, dvec3{200.0, y, 0.0}));
    }
    crowds.update_levels();
    for (const agent_handle agent : near)
    {
        CHECK(crowds.get(agent)->level == detail_level::full);
    }
    for (const agent_handle agent : middle)
    {
        CHECK(crowds.get(agent)->level == detail_level::reduced);
    }
    for (const agent_handle agent : far)
    {
        CHECK(crowds.get(agent)->level == detail_level::minimal);
    }

    const int updates = 64;
    for (int step = 0; step < updates; ++step)
    {
        crowds.update_levels();
        crowds.update(0.05);
    }
    // Every update, every fourth, every sixteenth; a level's skipped updates spread by slot.
    for (const agent_handle agent : near)
    {
        CHECK(crowds.get(agent)->steps == 64);
    }
    for (const agent_handle agent : middle)
    {
        CHECK(crowds.get(agent)->steps == 16);
    }
    for (const agent_handle agent : far)
    {
        CHECK(crowds.get(agent)->steps == 4);
    }

    // A reduced agent moves as far as a full one over the same time, in coarser steps.
    crowds.clear();
    const agent_handle full = crowds.spawn(kind, dvec3{0.0, 0.0, 0.0});
    const agent_handle coarse = crowds.spawn(kind, dvec3{60.0, 0.0, 0.0});
    crowds.set_goal(full, dvec3{0.0, 20.0, 0.0});
    crowds.set_goal(coarse, dvec3{60.0, 20.0, 0.0});
    for (int step = 0; step < 64; ++step)
    {
        crowds.update_levels();
        crowds.update(0.05);
    }
    CHECK(crowds.get(coarse)->level == detail_level::reduced);
    CHECK(crowds.get(coarse)->position.y == doctest::Approx(crowds.get(full)->position.y).epsilon(0.1));

    // With no viewer every agent is simulated in full.
    crowds.set_viewers({});
    crowds.update_levels();
    CHECK(crowds.get(coarse)->level == detail_level::full);
}

TEST_CASE("crowd: a level changes past its distance and a margin going out, at the distance coming back")
{
    crowd_world crowds;
    const auto kind = crowds.add_archetype(walker());
    const agent_handle agent = crowds.spawn(kind, dvec3{42.0, 0.0, 0.0});
    crowds.set_viewers({dvec3{0.0, 0.0, 0.0}});
    crowds.update_levels();
    // Past 40 m but within the margin of 4: still full.
    CHECK(crowds.get(agent)->level == detail_level::full);
    crowds.place(agent, dvec3{45.0, 0.0, 0.0});
    crowds.update_levels();
    CHECK(crowds.get(agent)->level == detail_level::reduced);
    crowds.place(agent, dvec3{41.0, 0.0, 0.0});
    crowds.update_levels();
    CHECK(crowds.get(agent)->level == detail_level::reduced);
    crowds.place(agent, dvec3{39.0, 0.0, 0.0});
    crowds.update_levels();
    CHECK(crowds.get(agent)->level == detail_level::full);

    // Off automatic, the level is game code's.
    crowds.set_lod(runtime::crowd::lod_settings{.automatic = false});
    crowds.set_level(agent, detail_level::minimal);
    crowds.update_levels();
    CHECK(crowds.get(agent)->level == detail_level::minimal);
}

TEST_CASE("crowd: a minimal agent advances only along its lane, and the reduced and minimal do not avoid")
{
    crowd_world crowds;
    crowds.set_lod(runtime::crowd::lod_settings{.automatic = false});
    const auto kind = crowds.add_archetype(walker());
    lane_desc road;
    road.points = {dvec3{0.0, 0.0, 0.0}, dvec3{100.0, 0.0, 0.0}};
    road.width = 0.0f;
    const auto lane = crowds.lanes().add(road);
    const agent_handle driver = crowds.spawn(kind, dvec3{0.0, 0.0, 0.0});
    const agent_handle walker_off_lane = crowds.spawn(kind, dvec3{0.0, 10.0, 0.0});
    crowds.set_lane(driver, lane);
    crowds.set_goal(walker_off_lane, dvec3{20.0, 10.0, 0.0});
    crowds.set_level(driver, detail_level::minimal);
    crowds.set_level(walker_off_lane, detail_level::minimal);
    for (int step = 0; step < 64; ++step)
    {
        crowds.update(0.05);
    }
    // 3.2 s at 2 m/s along the lane, on it; the one off a lane held where it was.
    const agent_view on_lane = *crowds.get(driver);
    CHECK(on_lane.position.x == doctest::Approx(6.4));
    CHECK(on_lane.position.y == doctest::Approx(0.0));
    CHECK(on_lane.lane_distance == doctest::Approx(6.4));
    CHECK(crowds.get(walker_off_lane)->position == dvec3{0.0, 10.0, 0.0});

    // Two reduced agents on one spot are not moved apart; two full ones are.
    const agent_handle a = crowds.spawn(kind, dvec3{50.0, 50.0, 0.0});
    const agent_handle b = crowds.spawn(kind, dvec3{50.0, 50.0, 0.0});
    crowds.set_level(a, detail_level::reduced);
    crowds.set_level(b, detail_level::reduced);
    for (int step = 0; step < 8; ++step)
    {
        crowds.update(0.05);
    }
    CHECK(crowds.get(a)->position == crowds.get(b)->position);
    crowds.set_level(a, detail_level::full);
    crowds.set_level(b, detail_level::full);
    for (int step = 0; step < 8; ++step)
    {
        crowds.update(0.05);
    }
    CHECK(core::math::distance(crowds.get(a)->position, crowds.get(b)->position) >= 0.59);
}

TEST_CASE("crowd: an agent's state survives promotion to a node and demotion back")
{
    promotion_fixture fixture;
    crowd_world& crowds = fixture.crowds;
    crowds.set_lod(runtime::crowd::lod_settings{.automatic = false});
    const auto kind = crowds.add_archetype(walker());
    lane_desc road;
    road.points = {dvec3{0.0, 0.0, 0.0}, dvec3{30.0, 0.0, 0.0}};
    road.width = 0.0f;
    const auto lane = crowds.lanes().add(road);
    const agent_handle agent = crowds.spawn(kind, dvec3{2.0, 0.0, 0.0});
    crowds.set_lane(agent, lane);
    crowds.set_level(agent, detail_level::reduced);
    for (int step = 0; step < 4; ++step)
    {
        crowds.update(0.05);
    }
    const agent_view before = *crowds.get(agent);

    runtime::node* promoted = crowds.promote(agent);
    REQUIRE(promoted != nullptr);
    CHECK(crowds.promote(agent) == nullptr);
    CHECK(crowds.promoted_node(agent) == promoted);
    CHECK(crowds.promoted_count() == 1);
    CHECK(promoted->world_position() == before.position);
    REQUIRE(promoted->get_component<runtime::crowd_agent_component>() != nullptr);
    CHECK(promoted->get_component<runtime::crowd_agent_component>()->agent == agent);
    CHECK(crowds.get(agent)->promoted);

    // While promoted the crowd does not move it; it follows its node, which gameplay moves.
    const std::uint64_t steps = crowds.get(agent)->steps;
    crowds.update(0.05);
    CHECK(crowds.get(agent)->steps == steps);
    promoted->set_world_position(dvec3{12.0, 0.5, 0.0});
    crowds.update_levels();
    CHECK(crowds.get(agent)->position == dvec3{12.0, 0.5, 0.0});
    CHECK(crowds.get(agent)->lane_distance == doctest::Approx(12.0));

    // Demoted, the node goes and the agent keeps its node's place, its lane, its level and its way.
    promoted->set_world_position(dvec3{15.0, 0.25, 0.0});
    CHECK(crowds.demote(agent));
    CHECK_FALSE(crowds.demote(agent));
    fixture.settle();
    CHECK(fixture.scenes.active_scene().node_count() == 0);
    const agent_view after = *crowds.get(agent);
    CHECK_FALSE(after.promoted);
    CHECK(crowds.promoted_count() == 0);
    CHECK(after.position == dvec3{15.0, 0.25, 0.0});
    CHECK(after.moving == runtime::crowd::movement::lane);
    CHECK(after.lane == lane);
    CHECK(after.lane_distance == doctest::Approx(15.0));
    CHECK(after.level == detail_level::reduced);
    CHECK(after.archetype == kind);
    // And goes on along its lane from there.
    crowds.set_level(agent, detail_level::full);
    for (int step = 0; step < 20; ++step)
    {
        crowds.update(0.05);
    }
    CHECK(crowds.get(agent)->position.x > 15.5);
    CHECK(crowds.get(agent)->lane_distance > 15.5);

    // A promoted agent despawned takes its node with it.
    REQUIRE(crowds.promote(agent) != nullptr);
    CHECK(crowds.despawn(agent));
    fixture.settle();
    CHECK(fixture.scenes.active_scene().node_count() == 0);
    CHECK(crowds.promoted_count() == 0);
}

TEST_CASE("crowd: the agents nearest a viewer are promoted, up to a limit, and demoted as it leaves")
{
    promotion_fixture fixture;
    crowd_world& crowds = fixture.crowds;
    const auto kind = crowds.add_archetype(walker());
    const agent_handle nearest = crowds.spawn(kind, dvec3{3.0, 0.0, 0.0});
    const agent_handle second = crowds.spawn(kind, dvec3{6.0, 0.0, 0.0});
    const agent_handle third = crowds.spawn(kind, dvec3{9.0, 0.0, 0.0});
    const agent_handle outside = crowds.spawn(kind, dvec3{30.0, 0.0, 0.0});
    crowds.set_promotion(runtime::crowd::promotion_settings{
        .automatic = true, .promote_distance = 12.0f, .demote_distance = 16.0f, .max_promoted = 2});
    crowds.set_viewers({dvec3{0.0, 0.0, 0.0}});
    crowds.update_levels();
    CHECK(crowds.get(nearest)->promoted);
    CHECK(crowds.get(second)->promoted);
    CHECK_FALSE(crowds.get(third)->promoted);
    CHECK_FALSE(crowds.get(outside)->promoted);
    CHECK(crowds.promoted_count() == 2);

    // A viewer that moves on keeps those within the demotion distance (14 m), demotes those past it and promotes
    // the nearest within the promotion distance.
    crowds.set_viewers({dvec3{20.0, 0.0, 0.0}});
    crowds.update_levels();
    CHECK_FALSE(crowds.get(nearest)->promoted);
    CHECK(crowds.get(second)->promoted);
    CHECK(crowds.get(outside)->promoted);
    CHECK_FALSE(crowds.get(third)->promoted);
    crowds.set_viewers({dvec3{23.0, 0.0, 0.0}});
    crowds.update_levels();
    fixture.settle();
    CHECK_FALSE(crowds.get(second)->promoted);
    CHECK(crowds.get(outside)->promoted);
    CHECK_FALSE(crowds.get(third)->promoted);
    CHECK(fixture.scenes.active_scene().node_count() == 1);

    // A promoted agent whose node went with its scene is a crowd agent again where the crowd last saw the node.
    runtime::node* node = crowds.promoted_node(outside);
    REQUIRE(node != nullptr);
    node->set_world_position(dvec3{8.0, 1.0, 0.0});
    crowds.update_levels();
    fixture.scenes.active_scene().destroy_node(*node);
    fixture.settle();
    crowds.set_promotion(runtime::crowd::promotion_settings{});
    crowds.update_levels();
    CHECK_FALSE(crowds.get(outside)->promoted);
    CHECK(crowds.get(outside)->position == dvec3{8.0, 1.0, 0.0});
    CHECK(crowds.promoted_count() == 0);
}

TEST_CASE("crowd: a promoted agent runs its archetype's behaviour tree, which knows where the agent was going")
{
    promotion_fixture fixture;
    tests::temporary_directory directory;
    const std::string tree = directory
                                 .write_file("wander.btree.json",
                                             R"({"format": "alphaengine.behavior_tree", "version": 1, "blackboard": {},
                            "root": {"type": "task", "task": "log", "name": "idle", "args": {"message": "idle"}}})")
                                 .string();
    archetype kind = walker();
    kind.promoted_tree = tree;
    const auto id = fixture.crowds.add_archetype(kind);
    const agent_handle agent = fixture.crowds.spawn(id, dvec3{0.0, 0.0, 0.0});
    fixture.crowds.set_goal(agent, dvec3{5.0, 6.0, 0.0});
    runtime::node* promoted = fixture.crowds.promote(agent);
    REQUIRE(promoted != nullptr);
    auto* runner = promoted->get_component<runtime::behavior_tree_component>();
    REQUIRE(runner != nullptr);
    REQUIRE(runner->board() != nullptr);
    const std::optional<dvec3> goal = runner->board()->get_position("crowd_goal");
    REQUIRE(goal.has_value());
    CHECK(goal->x == doctest::Approx(5.0));
    CHECK(goal->y == doctest::Approx(6.0));

    // A tree that does not load leaves the node without one.
    archetype broken = walker();
    broken.name = "broken";
    broken.promoted_tree = (directory.path() / "missing.btree.json").string();
    const auto broken_id = fixture.crowds.add_archetype(broken);
    runtime::node* plain = fixture.crowds.promote(fixture.crowds.spawn(broken_id, dvec3{1.0, 0.0, 0.0}));
    REQUIRE(plain != nullptr);
    CHECK(plain->get_component<runtime::behavior_tree_component>() == nullptr);
}

TEST_CASE("crowd: an agent demoted after a long promotion moves by one update on its first step")
{
    promotion_fixture fixture;
    crowd_world& crowds = fixture.crowds;
    crowds.set_lod(runtime::crowd::lod_settings{.automatic = false});
    const auto kind = crowds.add_archetype(walker());
    lane_desc road;
    road.points = {dvec3{0.0, 0.0, 0.0}, dvec3{200.0, 0.0, 0.0}};
    road.width = 0.0f;
    const auto lane = crowds.lanes().add(road);
    for (const detail_level level : {detail_level::full, detail_level::reduced, detail_level::minimal})
    {
        const agent_handle agent = crowds.spawn(kind, dvec3{10.0, 0.0, 0.0});
        crowds.set_lane(agent, lane);
        crowds.set_level(agent, level);
        // Walking at its top speed before it is promoted.
        for (int step = 0; step < 64; ++step)
        {
            crowds.update(0.05);
        }
        REQUIRE(crowds.promote(agent) != nullptr);
        // Twenty seconds promoted, its node standing still.
        for (int step = 0; step < 400; ++step)
        {
            crowds.update_levels();
            crowds.update(0.05);
        }
        REQUIRE(crowds.demote(agent));
        fixture.settle();
        const dvec3 before = crowds.get(agent)->position;
        // A level that skips updates moves on its own update, by the updates since it was demoted at most.
        double moved = 0.0;
        for (int step = 0; step < 16; ++step)
        {
            crowds.update(0.05);
            moved = std::max(moved, core::math::distance(crowds.get(agent)->position, before));
        }
        CAPTURE(static_cast<int>(level));
        CHECK(moved <= 2.0 * 0.05 * 16 + 1.0e-6);
        CHECK(moved > 0.0);
        crowds.despawn(agent);
    }
}
