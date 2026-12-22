// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file wind_bindings.cpp
 * @brief The @c wind table: how the scenes' wind blows at a point, and
 *        setting it (runtime/scripting/lua_behavior.hpp lists the API).
 */

#define LOG_CATEGORY "script"

#include <runtime/scripting/lua_state.hpp>

#include <cmath>
#include <cstdint>
#include <string>

#include <core/math/dvec3.hpp>
#include <core/math/vec2.hpp>
#include <core/math/vec3.hpp>
#include <rendering_engine/wind/wind_field.hpp>
#include <runtime/engine_services.hpp>
#include <runtime/wind.hpp>

namespace
{
    namespace math = core::math;
    using rendering_engine::wind_settings;
    using runtime::scripting::raise;

    // The engine's wind; an error when the host has none.
    runtime::wind_system& wind_of(const runtime::script_host::state& host)
    {
        if (host.services == nullptr || host.services->wind == nullptr)
        {
            raise("there is no wind in this engine");
        }
        return *host.services->wind;
    }

    // Reads the optional number `key` of the wind.set table into `out`.
    void read_number(const sol::table& table, const char* key, float& out)
    {
        const sol::object value = table[key];
        if (value.get_type() == sol::type::lua_nil)
        {
            return;
        }
        if (value.get_type() != sol::type::number || !std::isfinite(value.as<double>()))
        {
            raise(std::string{"wind.set: '"} + key + "' is a finite number");
        }
        out = value.as<float>();
    }

    // `settings` with the entries `table` gives.
    wind_settings settings_from(const sol::table& table, wind_settings settings)
    {
        const sol::object direction = table["direction"];
        if (direction.get_type() != sol::type::lua_nil)
        {
            if (!direction.is<math::vec2>())
            {
                raise("wind.set: 'direction' is a vec2");
            }
            settings.direction = direction.as<math::vec2>();
            const float length = math::length(settings.direction);
            if (!std::isfinite(length) || length <= 1.0e-6f)
            {
                raise("wind.set: 'direction' has no direction");
            }
        }
        read_number(table, "speed", settings.speed);
        read_number(table, "gust_strength", settings.gust_strength);
        read_number(table, "gust_size", settings.gust_size);
        read_number(table, "gust_turn", settings.gust_turn);
        read_number(table, "height_exponent", settings.height_exponent);
        read_number(table, "ground_height", settings.ground_height);
        const sol::object seed = table["seed"];
        if (seed.get_type() != sol::type::lua_nil)
        {
            if (!seed.is<std::uint32_t>())
            {
                raise("wind.set: 'seed' is an integer from 0 to 4294967295");
            }
            settings.seed = seed.as<std::uint32_t>();
        }
        return settings;
    }
} // namespace

void runtime::scripting::bind_wind(script_host::state& host)
{
    const script_host::state* owner = &host;
    sol::table wind = host.lua.create_named_table("wind");
    // wind.at(position[, time]): the velocity there, now or at a time of the simulation's clock.
    wind["at"] = [owner](const math::dvec3& position, sol::optional<double> time)
    {
        const wind_system& blowing = wind_of(*owner);
        return math::dvec3{blowing.at(position, time.value_or(blowing.time()))};
    };
    wind["level"] = [owner](const math::dvec3& position) { return wind_of(*owner).level(position); };
    // wind.set{...}: an entry left out keeps what the wind has now, or its default without one.
    wind["set"] = [owner](const sol::table& table)
    {
        wind_system& blowing = wind_of(*owner);
        blowing.set(settings_from(table, blowing.active() ? blowing.settings() : wind_settings{}));
    };
    wind["clear"] = [owner]() { wind_of(*owner).clear(); };
    wind["active"] = [owner]() { return wind_of(*owner).active(); };
    wind["time"] = [owner]() { return wind_of(*owner).time(); };
    // wind.settings(): the settings it blows by, or nil without a wind.
    wind["settings"] = [owner](sol::this_state state) -> sol::object
    {
        const wind_system& blowing = wind_of(*owner);
        if (!blowing.active())
        {
            return sol::make_object(state, sol::lua_nil);
        }
        const wind_settings& settings = blowing.settings();
        sol::table table = sol::state_view{state}.create_table(0, 8);
        table["direction"] = settings.direction;
        table["speed"] = settings.speed;
        table["gust_strength"] = settings.gust_strength;
        table["gust_size"] = settings.gust_size;
        table["gust_turn"] = settings.gust_turn;
        table["height_exponent"] = settings.height_exponent;
        table["ground_height"] = settings.ground_height;
        table["seed"] = settings.seed;
        return table;
    };
}
