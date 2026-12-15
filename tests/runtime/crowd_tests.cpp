// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <algorithm>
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

TEST_CASE("crowd: the level of detail is state an agent carries, and a lane must be one of the network's")
{
    crowd_world crowds;
    const auto kind = crowds.add_archetype(walker());
    const agent_handle agent = crowds.spawn(kind, dvec3{});
    CHECK_FALSE(crowds.set_lane(agent, 4));
    CHECK_FALSE(crowds.set_flow(agent, 2));
    CHECK(crowds.get(agent)->lane == runtime::crowd::no_lane);
    CHECK(crowds.set_level(agent, runtime::crowd::detail_level::minimal));
    CHECK(crowds.get(agent)->level == runtime::crowd::detail_level::minimal);
    crowds.despawn(agent);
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

namespace
{
    using runtime::crowd::flow_field;
    using runtime::crowd::flow_grid;
    using runtime::crowd::lane_desc;
    using runtime::crowd::lane_id;
    using runtime::crowd::lane_network;

    lane_desc lane_through(std::vector<dvec3> points, float width = 0.0f)
    {
        lane_desc lane;
        lane.points = std::move(points);
        lane.width = width;
        return lane;
    }

    double flat_distance(const dvec3& a, const dvec3& b)
    {
        return std::hypot(a.x - b.x, a.y - b.y);
    }
} // namespace

TEST_CASE("crowd: lanes are splines through their points, joined where an end meets a start")
{
    lane_network lanes;
    CHECK(lanes.add(lane_through({dvec3{0.0, 0.0, 0.0}})) == runtime::crowd::no_lane);
    const lane_id west = lanes.add(lane_through({dvec3{0.0, 0.0, 0.0}, dvec3{5.0, 0.0, 0.0}, dvec3{10.0, 0.0, 0.0}}));
    const lane_id north = lanes.add(lane_through({dvec3{10.3, 0.0, 0.0}, dvec3{10.0, 10.0, 0.0}}));
    const lane_id east = lanes.add(lane_through({dvec3{10.0, 0.0, 0.0}, dvec3{20.0, 0.0, 0.0}}));
    const lane_id far = lanes.add(lane_through({dvec3{14.0, 0.0, 0.0}, dvec3{14.0, 9.0, 0.0}}));
    REQUIRE(lanes.count() == 4);

    // The junction at (10, 0) leads into both lanes that start there, in id order.
    CHECK(std::vector<lane_id>(lanes.next(west).begin(), lanes.next(west).end()) == std::vector<lane_id>{north, east});
    CHECK(lanes.next(east).empty());
    CHECK(lanes.next(far).empty());

    // A straight lane is as long as its points are apart, and its points lie on it.
    CHECK(lanes.length(west) == doctest::Approx(10.0));
    CHECK(lanes.point_at(west, 2.5).x == doctest::Approx(2.5));
    CHECK(lanes.point_at(west, 99.0) == dvec3{10.0, 0.0, 0.0});
    CHECK(lanes.direction_at(west, 1.0).x == doctest::Approx(1.0f));
    CHECK(lanes.project(west, dvec3{7.0, 3.0, 0.0}) == doctest::Approx(7.0));
    // A curved spline passes through its own points.
    const lane_id bend =
        lanes.add(lane_through({dvec3{0.0, 20.0, 0.0}, dvec3{5.0, 25.0, 0.0}, dvec3{10.0, 20.0, 0.0}}));
    const double middle = lanes.project(bend, dvec3{5.0, 25.0, 0.0});
    CHECK(flat_distance(lanes.point_at(bend, middle), dvec3{5.0, 25.0, 0.0}) < 1.0e-6);
    CHECK(lanes.length(bend) > 2.0 * std::sqrt(50.0));

    // Removing or moving a lane joins the network again.
    const std::uint64_t revision = lanes.revision();
    CHECK(lanes.remove(north));
    CHECK(lanes.revision() > revision);
    CHECK(std::vector<lane_id>(lanes.next(west).begin(), lanes.next(west).end()) == std::vector<lane_id>{east});
    CHECK(lanes.update(far, lane_through({dvec3{10.0, 0.5, 0.0}, dvec3{10.0, -9.0, 0.0}})));
    CHECK(std::vector<lane_id>(lanes.next(west).begin(), lanes.next(west).end()) == std::vector<lane_id>{east, far});
    // A removed lane's id goes to the next lane added.
    CHECK(lanes.add(lane_through({dvec3{-5.0, 0.0, 0.0}, dvec3{0.0, 0.0, 0.0}})) == north);
    CHECK(std::vector<lane_id>(lanes.next(north).begin(), lanes.next(north).end()) == std::vector<lane_id>{west});
}

TEST_CASE("crowd: an agent follows its lane through a junction onto the next and stops at the last end")
{
    crowd_world crowds;
    const auto kind = crowds.add_archetype(walker());
    const lane_id west =
        crowds.lanes().add(lane_through({dvec3{0.0, 0.0, 0.0}, dvec3{5.0, 0.0, 0.0}, dvec3{10.0, 0.0, 0.0}}));
    const lane_id north =
        crowds.lanes().add(lane_through({dvec3{10.0, 0.0, 0.0}, dvec3{10.0, 5.0, 0.0}, dvec3{10.0, 10.0, 0.0}}));
    const agent_handle agent = crowds.spawn(kind, dvec3{0.0, 0.0, 0.0});
    REQUIRE(crowds.set_lane(agent, west));
    CHECK(crowds.get(agent)->moving == runtime::crowd::movement::lane);

    bool turned = false;
    double farthest_off = 0.0;
    for (int step = 0; step < 400 && !crowds.get(agent)->arrived; ++step)
    {
        crowds.update(0.05);
        const agent_view view = *crowds.get(agent);
        turned = turned || view.lane == north;
        // It keeps to its lanes, cutting the junction's corner by no more than its look ahead.
        farthest_off = std::max(farthest_off, std::min(std::abs(view.position.y), std::abs(view.position.x - 10.0)));
    }
    const agent_view end = *crowds.get(agent);
    CHECK(turned);
    CHECK(end.arrived);
    CHECK(end.lane == north);
    CHECK(flat_distance(end.position, dvec3{10.0, 10.0, 0.0}) <= 0.25 + 1.0e-3);
    CHECK(farthest_off < 1.5);
    CHECK(end.velocity.x == doctest::Approx(0.0f));

    // A lane removed under an agent stops it where it is.
    const agent_handle other = crowds.spawn(kind, dvec3{0.0, 0.0, 0.0});
    REQUIRE(crowds.set_lane(other, west));
    crowds.update(0.1);
    crowds.lanes().remove(west);
    crowds.update(0.1);
    CHECK(crowds.get(other)->moving == runtime::crowd::movement::none);
    CHECK(crowds.get(other)->lane == runtime::crowd::no_lane);
}

TEST_CASE("crowd: a lane's agents spread across its width and keep to its speed limit")
{
    crowd_world crowds;
    archetype runner = walker();
    runner.max_speed = 5.0f;
    const auto kind = crowds.add_archetype(runner);
    lane_desc road = lane_through({dvec3{0.0, 0.0, 0.0}, dvec3{100.0, 0.0, 0.0}}, 4.0f);
    road.speed_limit = 1.5f;
    const lane_id lane = crowds.lanes().add(road);
    std::vector<agent_handle> agents;
    for (int index = 0; index < 8; ++index)
    {
        agents.push_back(crowds.spawn(kind, dvec3{static_cast<double>(index) * 3.0, 0.0, 0.0}));
        crowds.set_lane(agents.back(), lane);
    }
    for (int step = 0; step < 100; ++step)
    {
        crowds.update(0.05);
    }
    double lowest = 0.0;
    double highest = 0.0;
    for (const agent_handle agent : agents)
    {
        const agent_view view = *crowds.get(agent);
        CHECK(core::math::length(dvec3{view.velocity}) <= 1.5 + 1.0e-4);
        CHECK(std::abs(view.position.y) <= 0.4 * 4.0 + 0.05);
        lowest = std::min(lowest, view.position.y);
        highest = std::max(highest, view.position.y);
    }
    CHECK(highest - lowest > 0.5);
}

TEST_CASE("crowd: a flow field reaches the goal from every reachable cell, around what blocks it")
{
    flow_grid grid = flow_grid::open(dvec3{0.0, 0.0, 0.0}, 1.0f, 20, 20);
    // A wall across the grid with a gap at its top, and a walled pocket no path reaches.
    grid.set_cost(dvec3{9.0, 0.0, 0.0}, dvec3{10.0, 15.5, 0.0}, runtime::crowd::blocked_cell);
    grid.set_cost(dvec3{14.0, 14.0, 0.0}, dvec3{19.0, 19.0, 0.0}, runtime::crowd::blocked_cell);
    grid.set_cost(dvec3{16.0, 16.0, 0.0}, dvec3{17.0, 17.0, 0.0}, 1);
    // A costly marsh the field goes around where it can.
    grid.set_cost(dvec3{2.0, 6.0, 0.0}, dvec3{6.0, 8.0, 0.0}, 50);
    const dvec3 goal{2.2, 2.7, 0.0};
    const flow_field field = runtime::crowd::build_flow_field(grid, goal);
    REQUIRE(field.goal_cell == *grid.cell_at(goal));

    std::size_t reachable = 0;
    for (std::uint32_t cell = 0; cell < grid.cell_count(); ++cell)
    {
        if (grid.costs[cell] == runtime::crowd::blocked_cell)
        {
            CHECK_FALSE(field.reachable(cell));
            continue;
        }
        if (!field.reachable(cell))
        {
            continue;
        }
        ++reachable;
        // Following the field from the cell reaches the goal's cell, each step onto an open cell closer to it.
        std::uint32_t at = cell;
        std::size_t steps = 0;
        while (at != field.goal_cell && steps <= grid.cell_count())
        {
            const std::uint32_t next = field.next[at];
            REQUIRE(next != at);
            CHECK(grid.costs[next] != runtime::crowd::blocked_cell);
            CHECK(field.integration[next] < field.integration[at]);
            at = next;
            ++steps;
        }
        CHECK(at == field.goal_cell);
    }
    // Every open cell but the walled pocket's reaches the goal.
    CHECK_FALSE(field.reachable(*grid.cell_at(dvec3{16.5, 16.5, 0.0})));
    CHECK(field.direction_at(dvec3{16.5, 16.5, 0.0}) == core::math::vec3{0.0f, 0.0f, 0.0f});
    std::size_t open = 0;
    for (const std::uint8_t cost : grid.costs)
    {
        open += cost != runtime::crowd::blocked_cell ? 1 : 0;
    }
    CHECK(reachable == open - 1);
    // Beyond the wall, the way leads up to the gap first; on the goal's cell, at the goal.
    CHECK(field.direction_at(dvec3{12.5, 2.5, 0.0}).y > 0.5f);
    CHECK(field.direction_at(dvec3{2.9, 2.1, 0.0}).x < 0.0f);
    CHECK(field.direction_at(dvec3{-1.0, 2.0, 0.0}) == core::math::vec3{0.0f, 0.0f, 0.0f});

    // A goal on a blocked cell or off the grid reaches nothing.
    CHECK_FALSE(runtime::crowd::build_flow_field(grid, dvec3{9.5, 3.5, 0.0}).reachable(0));
    CHECK_FALSE(runtime::crowd::build_flow_field(grid, dvec3{40.0, 3.5, 0.0}).reachable(0));

    // The same grid and goal build the same field.
    const flow_field again = runtime::crowd::build_flow_field(grid, goal);
    CHECK(again.next == field.next);
    CHECK(again.integration == field.integration);
}

TEST_CASE("crowd: agents down a flow field go around the wall to its goal")
{
    flow_grid grid = flow_grid::open(dvec3{0.0, 0.0, 0.0}, 1.0f, 20, 20);
    grid.set_cost(dvec3{9.0, 0.0, 0.0}, dvec3{10.0, 15.5, 0.0}, runtime::crowd::blocked_cell);
    crowd_world crowds;
    const auto kind = crowds.add_archetype(walker());
    const auto flow = crowds.add_flow_field(runtime::crowd::build_flow_field(grid, dvec3{2.5, 2.5, 0.0}));
    std::vector<agent_handle> agents;
    for (int index = 0; index < 6; ++index)
    {
        agents.push_back(crowds.spawn(kind, dvec3{16.5 + (index % 3), 2.5 + (index / 3), 0.0}));
        REQUIRE(crowds.set_flow(agents.back(), flow));
    }
    bool all_arrived = false;
    for (int step = 0; step < 1200 && !all_arrived; ++step)
    {
        crowds.update(0.05);
        all_arrived = true;
        for (const agent_handle agent : agents)
        {
            const agent_view view = *crowds.get(agent);
            all_arrived = all_arrived && view.arrived;
            // Never through the wall.
            const auto cell = grid.cell_at(view.position);
            REQUIRE(cell.has_value());
            CHECK(grid.costs[*cell] != runtime::crowd::blocked_cell);
        }
    }
    CHECK(all_arrived);
    for (const agent_handle agent : agents)
    {
        CHECK(flat_distance(crowds.get(agent)->position, dvec3{2.5, 2.5, 0.0}) < 2.0);
        CHECK(crowds.get(agent)->flow == flow);
    }

    // Removing the field stops its agents.
    CHECK(crowds.remove_flow_field(flow));
    CHECK_FALSE(crowds.remove_flow_field(flow));
    CHECK(crowds.get(agents[0])->moving == runtime::crowd::movement::none);
}

TEST_CASE("crowd: avoidance keeps agents' radii apart, standing or passing one another")
{
    crowd_world crowds;
    const auto kind = crowds.add_archetype(walker());
    archetype wide = walker();
    wide.name = "wide";
    wide.radius = 0.6f;
    const auto wide_kind = crowds.add_archetype(wide);

    // Twenty agents spawned on one spot spread out until none overlaps another.
    std::vector<agent_handle> heap;
    for (int index = 0; index < 20; ++index)
    {
        heap.push_back(crowds.spawn(index % 4 == 0 ? wide_kind : kind, dvec3{0.0, 0.0, 0.0}));
    }
    for (int step = 0; step < 120; ++step)
    {
        crowds.update(0.05);
    }
    const auto radius_of = [&crowds](agent_handle agent)
    { return static_cast<double>(crowds.archetype_of(crowds.get(agent)->archetype)->radius); };
    for (std::size_t a = 0; a < heap.size(); ++a)
    {
        for (std::size_t b = a + 1; b < heap.size(); ++b)
        {
            const double reach = radius_of(heap[a]) + radius_of(heap[b]);
            CHECK(flat_distance(crowds.get(heap[a])->position, crowds.get(heap[b])->position) >= reach * 0.98);
        }
    }
    crowds.clear();

    // Two lines of agents walking through each other pass without overlapping.
    std::vector<agent_handle> walkers;
    for (int index = 0; index < 5; ++index)
    {
        const double y = static_cast<double>(index) * 0.8;
        walkers.push_back(crowds.spawn(kind, dvec3{-6.0, y, 0.0}));
        crowds.set_goal(walkers.back(), dvec3{6.0, y + 0.1, 0.0});
        walkers.push_back(crowds.spawn(kind, dvec3{6.0, y + 0.1, 0.0}));
        crowds.set_goal(walkers.back(), dvec3{-6.0, y, 0.0});
    }
    double closest = 1.0e9;
    for (int step = 0; step < 400; ++step)
    {
        crowds.update(0.05);
        for (std::size_t a = 0; a < walkers.size(); ++a)
        {
            for (std::size_t b = a + 1; b < walkers.size(); ++b)
            {
                closest = std::min(closest,
                                   flat_distance(crowds.get(walkers[a])->position, crowds.get(walkers[b])->position));
            }
        }
    }
    CHECK(closest >= 0.6 * 0.95);
    std::size_t through = 0;
    for (std::size_t index = 0; index < walkers.size(); ++index)
    {
        through += crowds.get(walkers[index])->arrived ? 1 : 0;
    }
    CHECK(through >= walkers.size() - 2);

    // Without avoidance, agents on one spot stay on it.
    crowds.clear();
    crowds.set_avoidance(runtime::crowd::avoidance_settings{.enabled = false});
    const agent_handle a = crowds.spawn(kind, dvec3{1.0, 1.0, 0.0});
    const agent_handle b = crowds.spawn(kind, dvec3{1.0, 1.0, 0.0});
    crowds.update(0.05);
    CHECK(crowds.get(a)->position == crowds.get(b)->position);
}
