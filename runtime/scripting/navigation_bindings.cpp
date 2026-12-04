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

#include <optional>
#include <vector>

#include <core/math/vec3.hpp>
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

    sol::object point_or_nil(const sol::state_view& lua, const std::optional<math::vec3>& point)
    {
        return point.has_value() ? sol::make_object(lua, *point) : sol::make_object(lua, sol::lua_nil);
    }
} // namespace

void runtime::scripting::bind_navigation(script_host::state& host)
{
    script_host::state* owner = &host;
    sol::table navigation = host.lua.create_named_table("navigation");
    navigation["ready"] = [owner]() { return navigation_of(*owner).ready(); };
    navigation["find_path"] =
        [owner](const math::vec3& from, const math::vec3& to, sol::this_state state) -> sol::object
    {
        const std::vector<math::vec3> path = navigation_of(*owner).find_path(from, to);
        sol::state_view lua{state};
        if (path.empty())
        {
            return sol::make_object(lua, sol::lua_nil);
        }
        sol::table points = lua.create_table(static_cast<int>(path.size()), 0);
        for (const math::vec3& point : path)
        {
            points.add(point);
        }
        return points;
    };
    navigation["nearest"] = [owner](const math::vec3& point, sol::this_state state)
    { return point_or_nil(sol::state_view{state}, navigation_of(*owner).nearest_point(point)); };
    navigation["raycast"] = [owner](const math::vec3& from, const math::vec3& to, sol::this_state state)
    { return point_or_nil(sol::state_view{state}, navigation_of(*owner).raycast(from, to)); };
    navigation["rebuild"] = [owner]() { return navigation_of(*owner).rebuild(); };
    navigation["set_debug_draw"] = [owner](bool enabled) { navigation_of(*owner).set_debug_draw(enabled); };
    navigation["debug_draw"] = [owner]() { return navigation_of(*owner).debug_draw(); };
}
