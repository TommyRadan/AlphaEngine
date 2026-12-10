// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cmath>
#include <cstdint>
#include <vector>

#include <core/job_pool.hpp>
#include <runtime/crowd/crowd_world.hpp>

namespace
{
    using core::math::dvec3;
    using runtime::crowd::agent_handle;
    using runtime::crowd::agent_view;
    using runtime::crowd::archetype;
    using runtime::crowd::crowd_world;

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

    // A grid of agents, each sent to the mirror point of its spawn.
    void populate(crowd_world& crowds, std::size_t side)
    {
        const auto kind = crowds.add_archetype(walker());
        std::vector<dvec3> points;
        for (std::size_t x = 0; x < side; ++x)
        {
            for (std::size_t y = 0; y < side; ++y)
            {
                points.emplace_back(static_cast<double>(x) * 1.5, static_cast<double>(y) * 1.5, 0.0);
            }
        }
        const std::vector<agent_handle> agents = crowds.spawn(kind, points);
        for (std::size_t i = 0; i < agents.size(); ++i)
        {
            crowds.set_goal(agents[i], dvec3{-points[i].x, points[i].y * 0.5, 0.0});
        }
        // Some go again, so the arrays hold holes filled out of order.
        for (std::size_t i = 0; i < agents.size(); i += 7)
        {
            crowds.despawn(agents[i]);
        }
    }

    std::vector<agent_view> state_of(const crowd_world& crowds)
    {
        std::vector<agent_view> out;
        crowds.each([&out](const agent_view& view) { out.push_back(view); });
        return out;
    }
} // namespace

TEST_CASE("crowd: archetypes are found by name, and adding one of a known name replaces it")
{
    crowd_world crowds;
    const auto first = crowds.add_archetype(walker());
    archetype runner = walker();
    runner.name = "runner";
    runner.max_speed = 5.0f;
    const auto second = crowds.add_archetype(runner);
    CHECK(first == 0);
    CHECK(second == 1);
    CHECK(crowds.find_archetype("runner") == second);
    CHECK_FALSE(crowds.find_archetype("swimmer").has_value());

    runner.max_speed = 6.0f;
    CHECK(crowds.add_archetype(runner) == second);
    CHECK(crowds.archetypes().size() == 2);
    CHECK(crowds.archetype_of(second)->max_speed == doctest::Approx(6.0f));
    CHECK(crowds.archetype_of(7) == nullptr);
}

TEST_CASE("crowd: spawned agents live until despawned, and a stale handle reads as gone")
{
    crowd_world crowds;
    const auto kind = crowds.add_archetype(walker());
    CHECK(crowds.spawn(9, dvec3{}) == agent_handle{});

    const agent_handle a = crowds.spawn(kind, dvec3{1.0, 2.0, 3.0});
    const std::vector<dvec3> points{dvec3{4.0, 0.0, 0.0}, dvec3{5.0, 0.0, 0.0}};
    const std::vector<agent_handle> many = crowds.spawn(kind, points);
    REQUIRE(many.size() == 2);
    CHECK(crowds.count() == 3);
    CHECK(crowds.count(kind) == 3);
    CHECK(crowds.alive(a));

    const auto view = crowds.get(many[1]);
    REQUIRE(view.has_value());
    CHECK(view->position == dvec3{5.0, 0.0, 0.0});
    CHECK_FALSE(view->has_goal);
    CHECK(view->lane == runtime::crowd::no_lane);
    CHECK(view->level == runtime::crowd::detail_level::full);

    CHECK(crowds.despawn(a));
    CHECK_FALSE(crowds.despawn(a));
    CHECK_FALSE(crowds.alive(a));
    CHECK(crowds.count() == 2);
    // The moved agent keeps its handle and its state.
    CHECK(crowds.get(many[1])->position == dvec3{5.0, 0.0, 0.0});

    // A new agent takes the slot, under a new generation.
    const agent_handle b = crowds.spawn(kind, dvec3{});
    CHECK(b.slot == a.slot);
    CHECK(b.generation != a.generation);
    CHECK_FALSE(crowds.alive(a));
    CHECK_FALSE(crowds.set_goal(a, dvec3{}));
    CHECK(crowds.alive(b));
    CHECK(agent_handle::unpacked(b.packed()) == b);

    crowds.clear();
    CHECK(crowds.count() == 0);
    CHECK_FALSE(crowds.alive(b));
}

TEST_CASE("crowd: an agent with a goal speeds up, slows down and stops within its arrival radius")
{
    crowd_world crowds;
    const auto kind = crowds.add_archetype(walker());
    const agent_handle agent = crowds.spawn(kind, dvec3{0.0, 0.0, 0.0});
    const agent_handle idle = crowds.spawn(kind, dvec3{0.0, 5.0, 0.0});
    REQUIRE(crowds.set_goal(agent, dvec3{10.0, 0.0, 0.0}));

    crowds.update(0.1);
    // One step at 4 m/s² from standing still.
    CHECK(crowds.get(agent)->velocity.x == doctest::Approx(0.4f));
    float top_speed = 0.0f;
    for (int step = 0; step < 200 && !crowds.get(agent)->arrived; ++step)
    {
        crowds.update(0.1);
        top_speed = std::max(top_speed, crowds.get(agent)->velocity.x);
    }
    const agent_view arrived = *crowds.get(agent);
    CHECK(arrived.arrived);
    CHECK(top_speed == doctest::Approx(2.0f));
    CHECK(std::abs(arrived.position.x - 10.0) <= 0.25 + 1e-6);
    CHECK(arrived.velocity.x == doctest::Approx(0.0f));
    CHECK(crowds.get(idle)->position == dvec3{0.0, 5.0, 0.0});

    // Another goal sets it off again; clearing it stops it where it is.
    crowds.set_goal(agent, dvec3{10.0, 4.0, 0.0});
    CHECK_FALSE(crowds.get(agent)->arrived);
    crowds.update(0.1);
    crowds.update(0.1);
    CHECK(crowds.get(agent)->position.y > 0.0);
    CHECK(crowds.clear_goal(agent));
    const dvec3 held = crowds.get(agent)->position;
    crowds.update(0.1);
    CHECK(crowds.get(agent)->position == held);
    CHECK_FALSE(crowds.get(agent)->has_goal);
}

TEST_CASE("crowd: a radius query finds the agents within it, of an archetype when asked, in handle order")
{
    crowd_world crowds;
    const auto walkers = crowds.add_archetype(walker());
    archetype runner = walker();
    runner.name = "runner";
    const auto runners = crowds.add_archetype(runner);
    const agent_handle near_walker = crowds.spawn(walkers, dvec3{1.0, 0.0, 0.0});
    const agent_handle far_walker = crowds.spawn(walkers, dvec3{9.0, 0.0, 0.0});
    const agent_handle near_runner = crowds.spawn(runners, dvec3{0.0, 2.0, 0.0});
    const agent_handle edge = crowds.spawn(walkers, dvec3{0.0, 0.0, 3.0});

    // Despawning moves the last agent into the hole; the answer keeps its order.
    crowds.despawn(near_walker);
    const agent_handle refill = crowds.spawn(walkers, dvec3{0.5, 0.5, 0.0});

    std::vector<agent_handle> expected{refill, near_runner, edge};
    std::sort(expected.begin(), expected.end());
    CHECK(crowds.agents_within(dvec3{}, 3.0) == expected);
    std::vector<agent_handle> only_walkers{refill, edge};
    std::sort(only_walkers.begin(), only_walkers.end());
    CHECK(crowds.agents_within(dvec3{}, 3.0, walkers) == only_walkers);
    CHECK(crowds.agents_within(dvec3{9.0, 0.0, 0.0}, 0.1) == std::vector<agent_handle>{far_walker});
    CHECK(crowds.agents_within(dvec3{100.0, 0.0, 0.0}, 1.0).empty());

    // Far from the origin, positions keep their precision.
    const agent_handle remote = crowds.spawn(walkers, dvec3{1.0e7, 0.0, 0.0});
    CHECK(crowds.agents_within(dvec3{1.0e7 + 0.001, 0.0, 0.0}, 0.01) == std::vector<agent_handle>{remote});
}

TEST_CASE("crowd: lanes and levels of detail are state an agent carries")
{
    crowd_world crowds;
    const auto kind = crowds.add_archetype(walker());
    const agent_handle agent = crowds.spawn(kind, dvec3{});
    CHECK(crowds.set_lane(agent, 4));
    CHECK(crowds.set_level(agent, runtime::crowd::detail_level::minimal));
    CHECK(crowds.get(agent)->lane == 4);
    CHECK(crowds.get(agent)->level == runtime::crowd::detail_level::minimal);
    crowds.despawn(agent);
    CHECK_FALSE(crowds.set_lane(agent, 1));
    CHECK_FALSE(crowds.set_level(agent, runtime::crowd::detail_level::full));
}

TEST_CASE("crowd: the same agents, goals and steps give the same state, on the job pool or not")
{
    crowd_world serial;
    crowd_world pooled;
    crowd_world again;
    // More agents than one batch, so the pool splits them.
    populate(serial, 60);
    populate(pooled, 60);
    populate(again, 60);
    REQUIRE(serial.count() > crowd_world::batch_size);

    core::job_pool jobs;
    for (int step = 0; step < 50; ++step)
    {
        serial.update(1.0 / 60.0);
        pooled.update(1.0 / 60.0, &jobs);
        again.update(1.0 / 60.0, &jobs);
    }
    const std::vector<agent_view> a = state_of(serial);
    const std::vector<agent_view> b = state_of(pooled);
    const std::vector<agent_view> c = state_of(again);
    REQUIRE(a.size() == b.size());
    REQUIRE(a.size() == c.size());
    bool moved = false;
    for (std::size_t i = 0; i < a.size(); ++i)
    {
        CHECK(a[i].handle == b[i].handle);
        CHECK(a[i].position == b[i].position);
        CHECK(a[i].velocity == b[i].velocity);
        CHECK(a[i].arrived == b[i].arrived);
        CHECK(b[i].position == c[i].position);
        CHECK(b[i].velocity == c[i].velocity);
        moved = moved || a[i].velocity.x != 0.0f;
    }
    CHECK(moved);
    CHECK(serial.updates() == 50);
}
