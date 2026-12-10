// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file crowd_bindings.cpp
 * @brief The @c crowd table: the mass crowds' archetypes, agents, lanes,
 *        flow fields, avoidance, levels of detail and promotion
 *        (runtime/scripting/lua_behavior.hpp lists the API).
 */

#define LOG_CATEGORY "script"

#include <runtime/scripting/lua_state.hpp>

#include <alpha/config.hpp>

#include <cmath>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include <runtime/components/crowd_agent_component.hpp>
#include <runtime/crowd/crowd_world.hpp>
#include <runtime/crowd/flow_field.hpp>
#include <runtime/crowd/lane_network.hpp>
#include <runtime/engine_services.hpp>
#include <runtime/node.hpp>
#if ALPHA_WITH_PHYSICS
#include <runtime/crowd/crowd_navigation.hpp>
#include <runtime/navigation/navigation_world.hpp>
#endif

namespace
{
    using runtime::scripting::raise;
    namespace crowd = runtime::crowd;

    // The engine's crowds; an error when the host has none.
    crowd::crowd_world& crowds_of(const runtime::script_host::state& host)
    {
        if (host.services == nullptr || host.services->crowds == nullptr)
        {
            raise("there are no crowds in this engine");
        }
        return *host.services->crowds;
    }

    // An agent as Lua holds it: its handle packed into one integer.
    crowd::agent_handle agent_of(std::int64_t agent)
    {
        return crowd::agent_handle::unpacked(static_cast<std::uint64_t>(agent));
    }

    std::int64_t packed(crowd::agent_handle agent)
    {
        return static_cast<std::int64_t>(agent.packed());
    }

    // The archetype a name or an id names; an error for neither.
    crowd::archetype_id archetype_named(const crowd::crowd_world& crowds, const sol::object& kind)
    {
        if (kind.get_type() == sol::type::string)
        {
            const std::string name = kind.as<std::string>();
            if (const auto id = crowds.find_archetype(name))
            {
                return *id;
            }
            raise("there is no crowd archetype '" + name + "'");
        }
        if (kind.get_type() == sol::type::number)
        {
            const auto id = kind.as<std::int64_t>();
            if (id >= 0 && crowds.archetype_of(static_cast<crowd::archetype_id>(id)) != nullptr)
            {
                return static_cast<crowd::archetype_id>(id);
            }
        }
        raise("a crowd archetype is named by its name or its id");
        return 0;
    }

    sol::table handles_table(sol::state_view lua, const std::vector<crowd::agent_handle>& agents)
    {
        sol::table out = lua.create_table(static_cast<int>(agents.size()), 0);
        for (std::size_t index = 0; index < agents.size(); ++index)
        {
            out[index + 1] = packed(agents[index]);
        }
        return out;
    }

    const char* movement_name(crowd::movement moving)
    {
        switch (moving)
        {
        case crowd::movement::goal:
            return "goal";
        case crowd::movement::lane:
            return "lane";
        case crowd::movement::flow:
            return "flow";
        case crowd::movement::none:
            break;
        }
        return "none";
    }

    // A list of vec3 points; an error naming what for when an entry is not one.
    std::vector<core::math::dvec3> points_of(const sol::table& list, const char* what)
    {
        std::vector<core::math::dvec3> points;
        points.reserve(list.size());
        for (std::size_t index = 1; index <= list.size(); ++index)
        {
            const sol::object point = list[index];
            if (!point.is<core::math::dvec3>())
            {
                raise(std::string{what} + " takes a list of vec3 positions");
            }
            points.push_back(point.as<core::math::dvec3>());
        }
        return points;
    }

    core::math::dvec3 required_vec3(const sol::table& options, const char* key, const char* what)
    {
        const sol::object value = options[key];
        if (!value.is<core::math::dvec3>())
        {
            raise(std::string{what} + " needs a vec3 '" + key + "'");
        }
        return value.as<core::math::dvec3>();
    }

    // The flow field crowd.flow_field's options describe.
    crowd::flow_field field_of(const runtime::script_host::state& host, const sol::table& options)
    {
        const core::math::dvec3 goal = required_vec3(options, "goal", "crowd.flow_field");
        const core::math::dvec3 min = required_vec3(options, "min", "crowd.flow_field");
        const core::math::dvec3 max = required_vec3(options, "max", "crowd.flow_field");
        const float cell_size = options.get_or("cell_size", 1.0f);
        if (!(cell_size > 0.0f) || max.x <= min.x || max.y <= min.y)
        {
            raise("crowd.flow_field needs a positive cell_size and max beyond min");
        }
        if ((max.x - min.x) * (max.y - min.y) / (static_cast<double>(cell_size) * cell_size) > 4.0e6)
        {
            raise("crowd.flow_field's grid would hold more than four million cells");
        }
        crowd::flow_grid grid;
        if (options.get_or("navigation", false))
        {
#if ALPHA_WITH_PHYSICS
            if (host.services == nullptr || host.services->navigation == nullptr)
            {
                raise("there is no navigation mesh to build a flow field over");
            }
            grid = crowd::grid_from_navigation(*host.services->navigation, min, max, cell_size);
#else
            raise("this engine has no navigation mesh to build a flow field over");
#endif
        }
        else
        {
            const auto width = static_cast<std::uint32_t>(std::ceil((max.x - min.x) / cell_size));
            const auto height = static_cast<std::uint32_t>(std::ceil((max.y - min.y) / cell_size));
            grid = crowd::flow_grid::open(min, cell_size, width, height);
        }
        const sol::optional<sol::table> blocked = options["blocked"];
        if (blocked)
        {
            for (std::size_t index = 1; index <= blocked->size(); ++index)
            {
                const sol::optional<sol::table> box = (*blocked)[index];
                if (!box)
                {
                    raise("crowd.flow_field's blocked is a list of {min = vec3, max = vec3} boxes");
                }
                grid.set_cost(required_vec3(*box, "min", "a blocked box"),
                              required_vec3(*box, "max", "a blocked box"),
                              crowd::blocked_cell);
            }
        }
        return crowd::build_flow_field(grid, goal);
    }

    const char* level_name(crowd::detail_level level)
    {
        switch (level)
        {
        case crowd::detail_level::reduced:
            return "reduced";
        case crowd::detail_level::minimal:
            return "minimal";
        case crowd::detail_level::full:
            break;
        }
        return "full";
    }

    crowd::detail_level level_named(const std::string& name)
    {
        if (name == "full")
        {
            return crowd::detail_level::full;
        }
        if (name == "reduced")
        {
            return crowd::detail_level::reduced;
        }
        if (name == "minimal")
        {
            return crowd::detail_level::minimal;
        }
        raise("'" + name + "' is no crowd level of detail (full, reduced, minimal)");
        return crowd::detail_level::full;
    }
} // namespace

void runtime::scripting::bind_crowd(script_host::state& host)
{
    const script_host::state* owner = &host;
    sol::table table = host.lua.create_named_table("crowd");
    // crowd.add_archetype{name, radius, max_speed, max_acceleration, arrival_radius, promoted_prefab, promoted_tree}:
    // its id; replaces one of the same name.
    table["add_archetype"] = [owner](const sol::table& options)
    {
        crowd::archetype kind;
        const sol::optional<std::string> name = options["name"];
        if (!name || name->empty())
        {
            raise("a crowd archetype needs a name");
        }
        kind.name = *name;
        kind.radius = options.get_or("radius", kind.radius);
        kind.max_speed = options.get_or("max_speed", kind.max_speed);
        kind.max_acceleration = options.get_or("max_acceleration", kind.max_acceleration);
        kind.arrival_radius = options.get_or("arrival_radius", kind.arrival_radius);
        kind.promoted_prefab = options.get_or("promoted_prefab", std::string{});
        kind.promoted_tree = options.get_or("promoted_tree", std::string{});
        return crowds_of(*owner).add_archetype(kind);
    };
    // crowd.archetype(name): the archetype's id, or nil.
    table["archetype"] = [owner](const std::string& name, sol::this_state state) -> sol::object
    {
        const auto id = crowds_of(*owner).find_archetype(name);
        return id ? sol::make_object(state, *id) : sol::make_object(state, sol::lua_nil);
    };
    // crowd.spawn(archetype, position): the new agent.
    table["spawn"] = [owner](const sol::object& kind, const core::math::dvec3& position)
    {
        crowd::crowd_world& crowds = crowds_of(*owner);
        return packed(crowds.spawn(archetype_named(crowds, kind), position));
    };
    // crowd.spawn_many(archetype, {positions}): the new agents, in the positions' order.
    table["spawn_many"] = [owner](const sol::object& kind, const sol::table& positions, sol::this_state state)
    {
        crowd::crowd_world& crowds = crowds_of(*owner);
        const crowd::archetype_id id = archetype_named(crowds, kind);
        return handles_table(state, crowds.spawn(id, points_of(positions, "crowd.spawn_many")));
    };
    // crowd.despawn(agent): false when it was already gone.
    table["despawn"] = [owner](std::int64_t agent) { return crowds_of(*owner).despawn(agent_of(agent)); };
    // crowd.clear(): despawns every agent.
    table["clear"] = [owner]() { crowds_of(*owner).clear(); };
    table["alive"] = [owner](std::int64_t agent) { return crowds_of(*owner).alive(agent_of(agent)); };
    // crowd.count([archetype]): how many agents live, of every archetype or of one.
    table["count"] = [owner](const sol::object& kind)
    {
        crowd::crowd_world& crowds = crowds_of(*owner);
        if (kind.get_type() == sol::type::lua_nil || kind.get_type() == sol::type::none)
        {
            return crowds.count();
        }
        return crowds.count(archetype_named(crowds, kind));
    };
    // crowd.set_goal(agent, position) / crowd.clear_goal(agent) / crowd.place(agent, position): false when the
    // agent is gone.
    table["set_goal"] = [owner](std::int64_t agent, const core::math::dvec3& goal)
    { return crowds_of(*owner).set_goal(agent_of(agent), goal); };
    table["clear_goal"] = [owner](std::int64_t agent) { return crowds_of(*owner).clear_goal(agent_of(agent)); };
    table["place"] = [owner](std::int64_t agent, const core::math::dvec3& position)
    { return crowds_of(*owner).place(agent_of(agent), position); };
    // crowd.set_lane(agent, lane or nil) / crowd.set_flow(agent, field or nil): false when the agent is gone or the
    // lane or field is none; nil stops it.
    table["set_lane"] = [owner](std::int64_t agent, const sol::optional<std::uint32_t>& lane)
    { return crowds_of(*owner).set_lane(agent_of(agent), lane.value_or(crowd::no_lane)); };
    table["set_flow"] = [owner](std::int64_t agent, const sol::optional<std::uint32_t>& flow)
    { return crowds_of(*owner).set_flow(agent_of(agent), flow.value_or(crowd::no_flow)); };
    // crowd.set_level(agent, "full" | "reduced" | "minimal").
    table["set_level"] = [owner](std::int64_t agent, const std::string& level)
    { return crowds_of(*owner).set_level(agent_of(agent), level_named(level)); };
    // crowd.get(agent): {archetype, position, velocity, movement, goal, arrived, lane, lane_distance, flow, level,
    // promoted, steps}, or nil when it is gone.
    table["get"] = [owner](std::int64_t agent, sol::this_state state) -> sol::object
    {
        const crowd::crowd_world& crowds = crowds_of(*owner);
        const std::optional<crowd::agent_view> view = crowds.get(agent_of(agent));
        if (!view)
        {
            return sol::make_object(state, sol::lua_nil);
        }
        sol::state_view lua{state};
        sol::table out = lua.create_table(0, 13);
        out["archetype"] = crowds.archetype_of(view->archetype)->name;
        out["position"] = view->position;
        out["velocity"] = core::math::dvec3{view->velocity};
        if (view->has_goal)
        {
            out["goal"] = view->goal;
        }
        out["movement"] = movement_name(view->moving);
        out["arrived"] = view->arrived;
        if (view->lane != crowd::no_lane)
        {
            out["lane"] = view->lane;
            out["lane_distance"] = view->lane_distance;
        }
        if (view->flow != crowd::no_flow)
        {
            out["flow"] = view->flow;
        }
        out["level"] = level_name(view->level);
        out["promoted"] = view->promoted;
        out["steps"] = view->steps;
        return out;
    };
    // crowd.position(agent) / crowd.velocity(agent): nil when the agent is gone.
    table["position"] = [owner](std::int64_t agent, sol::this_state state) -> sol::object
    {
        const auto view = crowds_of(*owner).get(agent_of(agent));
        return view ? sol::make_object(state, view->position) : sol::make_object(state, sol::lua_nil);
    };
    table["velocity"] = [owner](std::int64_t agent, sol::this_state state) -> sol::object
    {
        const auto view = crowds_of(*owner).get(agent_of(agent));
        return view ? sol::make_object(state, core::math::dvec3{view->velocity})
                    : sol::make_object(state, sol::lua_nil);
    };
    // crowd.arrived(agent): whether it reached its goal and stopped there.
    table["arrived"] = [owner](std::int64_t agent)
    {
        const auto view = crowds_of(*owner).get(agent_of(agent));
        return view && view->arrived;
    };
    // crowd.query(position, radius[, archetype]): the agents within radius, in handle order.
    table["query"] =
        [owner](const core::math::dvec3& center, double radius, const sol::object& kind, sol::this_state state)
    {
        const crowd::crowd_world& crowds = crowds_of(*owner);
        std::optional<crowd::archetype_id> id;
        if (kind.get_type() != sol::type::lua_nil && kind.get_type() != sol::type::none)
        {
            id = archetype_named(crowds, kind);
        }
        return handles_table(state, crowds.agents_within(center, radius, id));
    };

    // crowd.add_lane({points}[, {width, speed_limit}]): the lane's id.
    table["add_lane"] = [owner](const sol::table& points, const sol::optional<sol::table>& options)
    {
        crowd::lane_desc desc;
        desc.points = points_of(points, "crowd.add_lane");
        if (desc.points.size() < 2)
        {
            raise("a crowd lane needs at least two points");
        }
        if (options)
        {
            desc.width = options->get_or("width", desc.width);
            desc.speed_limit = options->get_or("speed_limit", desc.speed_limit);
        }
        return crowds_of(*owner).lanes().add(desc);
    };
    // crowd.remove_lane(lane): false when it is no lane; its agents stop.
    table["remove_lane"] = [owner](std::uint32_t lane) { return crowds_of(*owner).remove_lane(lane); };
    // crowd.lanes(): every lane's id, in order.
    table["lanes"] = [owner](sol::this_state state)
    {
        const std::vector<crowd::lane_id> ids = crowds_of(*owner).lanes().ids();
        sol::state_view lua{state};
        sol::table out = lua.create_table(static_cast<int>(ids.size()), 0);
        for (std::size_t index = 0; index < ids.size(); ++index)
        {
            out[index + 1] = ids[index];
        }
        return out;
    };
    // crowd.lane_next(lane): the lanes it leads into at its end, in order.
    table["lane_next"] = [owner](std::uint32_t lane, sol::this_state state)
    {
        const std::span<const crowd::lane_id> next = crowds_of(*owner).lanes().next(lane);
        sol::state_view lua{state};
        sol::table out = lua.create_table(static_cast<int>(next.size()), 0);
        for (std::size_t index = 0; index < next.size(); ++index)
        {
            out[index + 1] = next[index];
        }
        return out;
    };
    // crowd.lane_length(lane): its length along its spline; 0 for no lane.
    table["lane_length"] = [owner](std::uint32_t lane) { return crowds_of(*owner).lanes().length(lane); };
    // crowd.lane_of(node): the lane the node's crowd_lane component made, or nil.
    table["lane_of"] = [owner](const node_ref& target, sol::this_state state) -> sol::object
    {
        const crowd::lane_id lane = crowds_of(*owner).lane_of(target.resolve());
        return lane != crowd::no_lane ? sol::make_object(state, lane) : sol::make_object(state, sol::lua_nil);
    };
    // crowd.flow_field{goal, min, max, cell_size, navigation, blocked}: the field's id.
    table["flow_field"] = [owner](const sol::table& options)
    { return crowds_of(*owner).add_flow_field(field_of(*owner, options)); };
    // crowd.remove_flow_field(field): false when it is no field; its agents stop.
    table["remove_flow_field"] = [owner](std::uint32_t flow) { return crowds_of(*owner).remove_flow_field(flow); };
    // crowd.set_avoidance{enabled, margin, strength, iterations} / crowd.avoidance(): how agents avoid one another.
    table["set_avoidance"] = [owner](const sol::table& options)
    {
        crowd::crowd_world& crowds = crowds_of(*owner);
        crowd::avoidance_settings settings = crowds.avoidance();
        settings.enabled = options.get_or("enabled", settings.enabled);
        settings.margin = options.get_or("margin", settings.margin);
        settings.strength = options.get_or("strength", settings.strength);
        settings.iterations = options.get_or("iterations", settings.iterations);
        crowds.set_avoidance(settings);
    };
    table["avoidance"] = [owner](sol::this_state state)
    {
        const crowd::avoidance_settings& settings = crowds_of(*owner).avoidance();
        sol::state_view lua{state};
        sol::table out = lua.create_table(0, 4);
        out["enabled"] = settings.enabled;
        out["margin"] = settings.margin;
        out["strength"] = settings.strength;
        out["iterations"] = settings.iterations;
        return out;
    };
    // crowd.set_debug_draw(enabled) / crowd.debug_draw(): whether tools builds draw the lanes and flow fields.
    table["set_debug_draw"] = [owner](bool enabled) { crowds_of(*owner).set_debug_draw(enabled); };
    table["debug_draw"] = [owner]() { return crowds_of(*owner).debug_draw(); };
    // crowd.set_lod{automatic, follow_players, reduced_distance, minimal_distance, margin, reduced_interval,
    // minimal_interval} / crowd.lod(): how the levels of detail are set and how often each moves.
    table["set_lod"] = [owner](const sol::table& options)
    {
        crowd::crowd_world& crowds = crowds_of(*owner);
        crowd::lod_settings settings = crowds.lod();
        settings.automatic = options.get_or("automatic", settings.automatic);
        settings.follow_players = options.get_or("follow_players", settings.follow_players);
        settings.reduced_distance = options.get_or("reduced_distance", settings.reduced_distance);
        settings.minimal_distance = options.get_or("minimal_distance", settings.minimal_distance);
        settings.margin = options.get_or("margin", settings.margin);
        settings.reduced_interval = options.get_or("reduced_interval", settings.reduced_interval);
        settings.minimal_interval = options.get_or("minimal_interval", settings.minimal_interval);
        crowds.set_lod(settings);
    };
    table["lod"] = [owner](sol::this_state state)
    {
        const crowd::lod_settings& settings = crowds_of(*owner).lod();
        sol::state_view lua{state};
        sol::table out = lua.create_table(0, 7);
        out["automatic"] = settings.automatic;
        out["follow_players"] = settings.follow_players;
        out["reduced_distance"] = settings.reduced_distance;
        out["minimal_distance"] = settings.minimal_distance;
        out["margin"] = settings.margin;
        out["reduced_interval"] = settings.reduced_interval;
        out["minimal_interval"] = settings.minimal_interval;
        return out;
    };
    // crowd.set_viewers({positions}) / crowd.viewers(): where the levels and the promotion measure from (the engine
    // sets them every frame while lod's follow_players is on).
    table["set_viewers"] = [owner](const sol::table& positions)
    { crowds_of(*owner).set_viewers(points_of(positions, "crowd.set_viewers")); };
    table["viewers"] = [owner](sol::this_state state)
    {
        const std::vector<core::math::dvec3>& viewers = crowds_of(*owner).viewers();
        sol::state_view lua{state};
        sol::table out = lua.create_table(static_cast<int>(viewers.size()), 0);
        for (std::size_t index = 0; index < viewers.size(); ++index)
        {
            out[index + 1] = viewers[index];
        }
        return out;
    };
    // crowd.set_promotion{automatic, promote_distance, demote_distance, max_promoted} / crowd.promotion().
    table["set_promotion"] = [owner](const sol::table& options)
    {
        crowd::crowd_world& crowds = crowds_of(*owner);
        crowd::promotion_settings settings = crowds.promotion();
        settings.automatic = options.get_or("automatic", settings.automatic);
        settings.promote_distance = options.get_or("promote_distance", settings.promote_distance);
        settings.demote_distance = options.get_or("demote_distance", settings.demote_distance);
        settings.max_promoted = options.get_or("max_promoted", settings.max_promoted);
        crowds.set_promotion(settings);
    };
    table["promotion"] = [owner](sol::this_state state)
    {
        const crowd::promotion_settings& settings = crowds_of(*owner).promotion();
        sol::state_view lua{state};
        sol::table out = lua.create_table(0, 4);
        out["automatic"] = settings.automatic;
        out["promote_distance"] = settings.promote_distance;
        out["demote_distance"] = settings.demote_distance;
        out["max_promoted"] = settings.max_promoted;
        return out;
    };
    // crowd.promote(agent): the node it became, or nil; crowd.demote(agent): false when it was not promoted.
    table["promote"] = [owner](std::int64_t agent, sol::this_state state) -> sol::object
    {
        node* made = crowds_of(*owner).promote(agent_of(agent));
        return made != nullptr ? sol::make_object(state, make_node_ref(*made)) : sol::make_object(state, sol::lua_nil);
    };
    table["demote"] = [owner](std::int64_t agent) { return crowds_of(*owner).demote(agent_of(agent)); };
    // crowd.promoted_node(agent): the node it is promoted to, or nil; crowd.promoted_count().
    table["promoted_node"] = [owner](std::int64_t agent, sol::this_state state) -> sol::object
    {
        node* promoted = crowds_of(*owner).promoted_node(agent_of(agent));
        return promoted != nullptr ? sol::make_object(state, make_node_ref(*promoted))
                                   : sol::make_object(state, sol::lua_nil);
    };
    table["promoted_count"] = [owner]() { return crowds_of(*owner).promoted_count(); };
    // crowd.agent_of(node): the agent a promoted node stands for, or nil.
    table["agent_of"] = [owner](const node_ref& target, sol::this_state state) -> sol::object
    {
        node& resolved = target.resolve();
        const auto* mark = resolved.get_component<runtime::crowd_agent_component>();
        if (mark == nullptr || !crowds_of(*owner).alive(mark->agent))
        {
            return sol::make_object(state, sol::lua_nil);
        }
        return sol::make_object(state, packed(mark->agent));
    };
}
