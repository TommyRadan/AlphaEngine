// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file navigation_bindings.cpp
 * @brief The @c navigation table: path queries over the engine's
 *        navigation mesh and its debug drawing
 *        (runtime/scripting/lua_behavior.hpp lists the API). A
 *        @c nav_agent component's methods are with the other components'
 *        (component_bindings.cpp).
 */

#define LOG_CATEGORY "script"

#include <runtime/scripting/lua_state.hpp>

#include <algorithm>
#include <cstddef>
#include <optional>
#include <string>
#include <vector>

#include <assets/nav_volume.hpp>
#include <assets/navmesh_data.hpp>
#include <core/math/dvec3.hpp>
#include <core/os/os.hpp>
#include <core/vfs/vfs.hpp>
#include <runtime/engine_services.hpp>
#include <runtime/navigation/navigation_world.hpp>

namespace
{
    namespace math = core::math;
    using runtime::scripting::raise;

    // The engine's navigation; an error when there is none.
    runtime::navigation::world& navigation_of(const runtime::script_host::state& host)
    {
        if (host.services == nullptr || host.services->navigation == nullptr)
        {
            raise("there is no navigation in this engine");
        }
        return *host.services->navigation;
    }

    sol::object point_or_nil(const sol::state_view& lua, const std::optional<math::dvec3>& point)
    {
        return point.has_value() ? sol::make_object(lua, *point) : sol::make_object(lua, sol::lua_nil);
    }

    std::vector<std::string> read_names(const sol::object& value, const char* key)
    {
        std::vector<std::string> names;
        if (value.get_type() == sol::type::lua_nil)
        {
            return names;
        }
        if (value.get_type() != sol::type::table)
        {
            raise(std::string{"a navigation filter's "} + key + " must be a list of flag names");
        }
        for (const auto& [index, entry] : value.as<sol::table>())
        {
            if (entry.get_type() != sol::type::string)
            {
                raise(std::string{"a navigation filter's "} + key + " must be a list of flag names");
            }
            names.push_back(entry.as<std::string>());
        }
        return names;
    }

    // The filter of an optional filter argument; the default for nil.
    runtime::navigation::query_filter filter_argument(const sol::optional<sol::table>& table)
    {
        return table.has_value() ? runtime::scripting::read_query_filter(*table) : runtime::navigation::query_filter{};
    }
} // namespace

runtime::navigation::query_filter runtime::scripting::read_query_filter(const sol::table& table)
{
    runtime::navigation::query_filter filter;
    const sol::object type = table["agent_type"];
    if (type.get_type() == sol::type::string)
    {
        filter.agent_type = type.as<std::string>();
    }
    else if (type.get_type() != sol::type::lua_nil)
    {
        raise("a navigation filter's agent_type must be a name");
    }
    filter.include = read_names(table["include"], "include");
    filter.exclude = read_names(table["exclude"], "exclude");
    const sol::object costs = table["costs"];
    if (costs.get_type() == sol::type::table)
    {
        for (const auto& [name, cost] : costs.as<sol::table>())
        {
            if (name.get_type() != sol::type::string || cost.get_type() != sol::type::number)
            {
                raise("a navigation filter's costs must map area names to numbers");
            }
            filter.costs.emplace_back(name.as<std::string>(), cost.as<float>());
        }
        // Lua's iteration order is not stable; a filter's costs compare by value.
        std::sort(filter.costs.begin(), filter.costs.end());
    }
    else if (costs.get_type() != sol::type::lua_nil)
    {
        raise("a navigation filter's costs must map area names to numbers");
    }
    return filter;
}

sol::table runtime::scripting::write_query_filter(sol::state_view lua, const navigation::query_filter& filter)
{
    sol::table table = lua.create_table();
    if (!filter.agent_type.empty())
    {
        table["agent_type"] = filter.agent_type;
    }
    if (!filter.include.empty())
    {
        table["include"] = sol::as_table(filter.include);
    }
    if (!filter.exclude.empty())
    {
        table["exclude"] = sol::as_table(filter.exclude);
    }
    if (!filter.costs.empty())
    {
        sol::table costs = lua.create_table();
        for (const auto& [name, cost] : filter.costs)
        {
            costs[name] = cost;
        }
        table["costs"] = costs;
    }
    return table;
}

void runtime::scripting::bind_navigation(script_host::state& host)
{
    script_host::state* owner = &host;
    sol::table navigation = host.lua.create_named_table("navigation");
    navigation["ready"] = [owner](const sol::optional<std::string>& type)
    { return navigation_of(*owner).ready(type.value_or(std::string{})); };
    navigation["find_path"] = [owner](const math::dvec3& from,
                                      const math::dvec3& to,
                                      const sol::optional<sol::table>& filter,
                                      sol::this_state state) -> sol::object
    {
        const std::vector<math::dvec3> path = navigation_of(*owner).find_path(from, to, filter_argument(filter));
        sol::state_view lua{state};
        if (path.empty())
        {
            return sol::make_object(lua, sol::lua_nil);
        }
        sol::table points = lua.create_table(static_cast<int>(path.size()), 0);
        for (const math::dvec3& point : path)
        {
            points.add(point);
        }
        return points;
    };
    navigation["plan_path"] = [owner](const math::dvec3& from,
                                      const math::dvec3& to,
                                      const sol::optional<sol::table>& filter,
                                      sol::this_state state) -> sol::object
    {
        const runtime::navigation::path_result path =
            navigation_of(*owner).plan_path(from, to, filter_argument(filter));
        sol::state_view lua{state};
        if (path.points.empty())
        {
            return sol::make_object(lua, sol::lua_nil);
        }
        sol::table points = lua.create_table(static_cast<int>(path.points.size()), 0);
        for (const math::dvec3& point : path.points)
        {
            points.add(point);
        }
        sol::table result = lua.create_table(0, 4);
        result["points"] = points;
        result["detailed"] = path.detailed;
        result["complete"] = path.complete;
        result["ends_unloaded"] = path.ends_unloaded;
        return result;
    };
    navigation["nearest"] =
        [owner](const math::dvec3& point, const sol::optional<sol::table>& filter, sol::this_state state) {
            return point_or_nil(sol::state_view{state},
                                navigation_of(*owner).nearest_point(point, filter_argument(filter)));
        };
    navigation["raycast"] = [owner](const math::dvec3& from,
                                    const math::dvec3& to,
                                    const sol::optional<sol::table>& filter,
                                    sol::this_state state)
    { return point_or_nil(sol::state_view{state}, navigation_of(*owner).raycast(from, to, filter_argument(filter))); };
    navigation["find_flying_path"] =
        [owner](const math::dvec3& from, const math::dvec3& to, sol::this_state state) -> sol::object
    {
        const std::vector<math::dvec3> path = navigation_of(*owner).find_flying_path(from, to);
        sol::state_view lua{state};
        if (path.empty())
        {
            return sol::make_object(lua, sol::lua_nil);
        }
        sol::table points = lua.create_table(static_cast<int>(path.size()), 0);
        for (const math::dvec3& point : path)
        {
            points.add(point);
        }
        return points;
    };
    navigation["volume_ready"] = [owner](const sol::optional<math::dvec3>& point)
    {
        return navigation_of(*owner).volume_ready(point.has_value() ? std::optional<math::dvec3>{*point}
                                                                    : std::optional<math::dvec3>{});
    };
    navigation["bake_volume"] = [owner](const runtime::scripting::node_ref& volume_node, const std::string& path)
    {
        const std::optional<assets::nav_volume::volume> volume =
            navigation_of(*owner).bake_volume(volume_node.resolve());
        if (!volume)
        {
            raise("the node has no navigation volume to bake");
        }
        const std::vector<std::byte> bytes = assets::nav_volume::write_volume(*volume);
        std::string error;
        if (!core::default_vfs().write_file(core::os::utf8_path(path), bytes.data(), bytes.size(), &error))
        {
            raise("the baked navigation volume was not written to '" + path + "': " + error);
        }
        return static_cast<int>(volume->nodes.size());
    };
    navigation["rebuild"] = [owner]() { return navigation_of(*owner).rebuild(); };
    navigation["set_debug_draw"] = [owner](bool enabled) { navigation_of(*owner).set_debug_draw(enabled); };
    navigation["debug_draw"] = [owner]() { return navigation_of(*owner).debug_draw(); };
    navigation["bake"] = [owner](const std::string& path)
    {
        const std::optional<assets::navmesh::baked_mesh> baked = navigation_of(*owner).bake();
        if (!baked)
        {
            raise("there is no navigation mesh to bake");
        }
        const std::vector<std::byte> bytes = assets::navmesh::write_baked_mesh(*baked);
        std::string error;
        if (!core::default_vfs().write_file(core::os::utf8_path(path), bytes.data(), bytes.size(), &error))
        {
            raise("the baked navigation mesh was not written to '" + path + "': " + error);
        }
        return static_cast<int>(baked->tiles.size());
    };
}
