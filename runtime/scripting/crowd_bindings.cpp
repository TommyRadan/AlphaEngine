// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file crowd_bindings.cpp
 * @brief The @c crowd table: the mass crowds' archetypes and agents
 *        (runtime/scripting/lua_behavior.hpp lists the API).
 */

#define LOG_CATEGORY "script"

#include <runtime/scripting/lua_state.hpp>

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include <runtime/crowd/crowd_world.hpp>
#include <runtime/engine_services.hpp>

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
    // crowd.add_archetype{name, radius, max_speed, max_acceleration, arrival_radius}: its id; replaces one of the
    // same name.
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
        std::vector<core::math::dvec3> points;
        points.reserve(positions.size());
        for (std::size_t index = 1; index <= positions.size(); ++index)
        {
            const sol::object point = positions[index];
            if (!point.is<core::math::dvec3>())
            {
                raise("crowd.spawn_many takes a list of vec3 positions");
            }
            points.push_back(point.as<core::math::dvec3>());
        }
        return handles_table(state, crowds.spawn(id, points));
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
    // crowd.set_lane(agent, lane or nil) / crowd.set_level(agent, "full" | "reduced" | "minimal").
    table["set_lane"] = [owner](std::int64_t agent, const sol::optional<std::uint32_t>& lane)
    { return crowds_of(*owner).set_lane(agent_of(agent), lane.value_or(crowd::no_lane)); };
    table["set_level"] = [owner](std::int64_t agent, const std::string& level)
    { return crowds_of(*owner).set_level(agent_of(agent), level_named(level)); };
    // crowd.get(agent): {archetype, position, velocity, goal, arrived, lane, level}, or nil when it is gone.
    table["get"] = [owner](std::int64_t agent, sol::this_state state) -> sol::object
    {
        const crowd::crowd_world& crowds = crowds_of(*owner);
        const std::optional<crowd::agent_view> view = crowds.get(agent_of(agent));
        if (!view)
        {
            return sol::make_object(state, sol::lua_nil);
        }
        sol::state_view lua{state};
        sol::table out = lua.create_table(0, 8);
        out["archetype"] = crowds.archetype_of(view->archetype)->name;
        out["position"] = view->position;
        out["velocity"] = core::math::dvec3{view->velocity};
        if (view->has_goal)
        {
            out["goal"] = view->goal;
        }
        out["arrived"] = view->arrived;
        if (view->lane != crowd::no_lane)
        {
            out["lane"] = view->lane;
        }
        out["level"] = level_name(view->level);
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
}
