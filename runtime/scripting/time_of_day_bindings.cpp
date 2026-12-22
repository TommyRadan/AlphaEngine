// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file time_of_day_bindings.cpp
 * @brief The @c time_of_day table: the date, time and place of the loaded
 *        scenes' time of day, and where its sun and moon stand
 *        (runtime/scripting/lua_behavior.hpp lists the API).
 */

#include <runtime/scripting/lua_state.hpp>

#include <optional>
#include <string>
#include <tuple>
#include <utility>

#include <core/ephemeris.hpp>
#include <runtime/components/time_of_day_component.hpp>
#include <runtime/engine_services.hpp>

namespace
{
    using runtime::scripting::raise;

    // The loaded scenes' time of day, or null.
    runtime::time_of_day_component* find_in(const runtime::script_host::state& host)
    {
        return host.services != nullptr && host.services->scenes != nullptr
                   ? runtime::find_time_of_day(*host.services->scenes)
                   : nullptr;
    }

    // What @p read gives of the loaded scenes' time of day; nil when there is none.
    template<typename Read>
    auto read_from(const runtime::script_host::state& host,
                   Read read) -> std::optional<decltype(read(std::declval<const runtime::time_of_day_component&>()))>
    {
        const runtime::time_of_day_component* found = find_in(host);
        if (found == nullptr)
        {
            return std::nullopt;
        }
        return read(*found);
    }

    void write_position(sol::table& out, const core::sky_position& position)
    {
        out["direction"] = position.direction;
        out["altitude"] = position.altitude;
        out["azimuth"] = position.azimuth;
    }
} // namespace

void runtime::scripting::bind_time_of_day(script_host::state& host)
{
    const script_host::state* owner = &host;
    sol::table table = host.lua.create_named_table("time_of_day");
    // Every reader gives nil, and every setter false, while no loaded scene has a time of day.

    // time_of_day.date(): the UTC date, "2024-06-21".
    table["date"] = [owner]()
    { return read_from(*owner, [](const time_of_day_component& found) { return core::to_string(found.date()); }); };
    // time_of_day.set_date(date): sets it and keeps the hours; an error for text that is no date.
    table["set_date"] = [owner](const std::string& text)
    {
        const std::optional<core::calendar_date> date = core::parse_date(text);
        if (!date)
        {
            raise("time_of_day.set_date: '" + text + "' is not a date (\"2024-06-21\")");
        }
        time_of_day_component* found = find_in(*owner);
        return found != nullptr && found->set_date(*date);
    };
    // time_of_day.hours(): the hours since midnight UTC, from 0 to below 24.
    table["hours"] = [owner]()
    { return read_from(*owner, [](const time_of_day_component& found) { return found.hours(); }); };
    // time_of_day.set_hours(hours): sets them and keeps the date; an error outside 0 to 24, the next midnight.
    table["set_hours"] = [owner](double hours)
    {
        if (!(hours >= 0.0 && hours <= 24.0))
        {
            raise("time_of_day.set_hours: the hours go from 0 to 24");
        }
        time_of_day_component* found = find_in(*owner);
        return found != nullptr && found->set_hours(hours);
    };
    // time_of_day.scale(): the seconds that pass per second of game time.
    table["scale"] = [owner]()
    { return read_from(*owner, [](const time_of_day_component& found) { return found.time_scale(); }); };
    // time_of_day.set_scale(scale): 0 holds the time, 1 is real time; an error for a negative or non-finite one.
    table["set_scale"] = [owner](double scale)
    {
        if (!time_of_day_component{}.set_time_scale(scale))
        {
            raise("time_of_day.set_scale: the scale is a finite number, 0 or more");
        }
        time_of_day_component* found = find_in(*owner);
        return found != nullptr && found->set_time_scale(scale);
    };
    // time_of_day.place(): the latitude and the longitude, in degrees, north and east positive.
    table["place"] = [owner](sol::this_state state) -> std::tuple<sol::object, sol::object>
    {
        const time_of_day_component* found = find_in(*owner);
        if (found == nullptr)
        {
            return {sol::make_object(state, sol::lua_nil), sol::make_object(state, sol::lua_nil)};
        }
        return {sol::make_object(state, found->place().latitude), sol::make_object(state, found->place().longitude)};
    };
    // time_of_day.set_place(latitude, longitude): an error outside -90 to 90 and -180 to 180.
    table["set_place"] = [owner](double latitude, double longitude)
    {
        const core::geographic_place place{latitude, longitude};
        if (!time_of_day_component{}.set_place(place))
        {
            raise("time_of_day.set_place: the latitude goes from -90 to 90 and the longitude from -180 to 180");
        }
        time_of_day_component* found = find_in(*owner);
        return found != nullptr && found->set_place(place);
    };
    // time_of_day.sun(): where the sun stands, { direction, altitude, azimuth }: the unit vector to it, the degrees
    // above the horizon and the degrees clockwise from north.
    table["sun"] = [owner](sol::this_state state) -> std::optional<sol::table>
    {
        return read_from(*owner,
                         [state](const time_of_day_component& found)
                         {
                             sol::table out = sol::state_view{state}.create_table(0, 3);
                             write_position(out, found.sun_position());
                             return out;
                         });
    };
    // time_of_day.moon(): where the moon stands, as sun() has it, with its distance (kilometres), its phase (0 new,
    // 0.5 full, below 1) and its illuminated_fraction (0 to 1).
    table["moon"] = [owner](sol::this_state state) -> std::optional<sol::table>
    {
        return read_from(*owner,
                         [state](const time_of_day_component& found)
                         {
                             const core::moon_position moon = found.moon_position();
                             sol::table out = sol::state_view{state}.create_table(0, 6);
                             write_position(out, moon.sky);
                             out["distance"] = moon.distance;
                             out["phase"] = moon.phase;
                             out["illuminated_fraction"] = moon.illuminated_fraction;
                             return out;
                         });
    };
}
