// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file component_types_world.cpp
 * @brief Registers the save game, world streaming, wind and time of day components.
 *
 * - @c "save": marks its node as part of save games, with its save key and
 *   whether the pose and the active flag are saved
 *   (runtime/components/save_component.hpp).
 * - @c "streaming_source": the radius, in metres, a streamed world loads
 *   its cells within, the radius it activates them within (negative:
 *   every cell it loads) and its priority at a grid's cell limit
 *   (runtime/components/streaming_source_component.hpp).
 * - @c "time_of_day": the date (@c "2024-06-21") and the hours since
 *   midnight, both UTC, the latitude and longitude in degrees, how fast the
 *   time passes, the names of the sun's and the moon's nodes and their
 *   intensities; kept in save games
 *   (runtime/components/time_of_day_component.hpp).
 * - @c "world_object": the grid an object of a world edited as one streams
 *   on, or that it is always loaded, and the data layers it belongs to
 *   (runtime/components/world_object_component.hpp).
 * - @c "wind": the scene's wind: its direction in the ground's plane, its
 *   speed in metres per second 10 metres up, its gusts' strength (0 to 1),
 *   size in metres and turn in degrees, the exponent of its profile over
 *   height, the ground's height and the gusts' seed
 *   (runtime/components/wind_component.hpp).
 * - @c "wind_zone": the volume the wind is changed in (@c "box" or
 *   @c "sphere", its half extents or radius), the distance it eases out
 *   over, the scale of the wind's speed and its turn in degrees
 *   (runtime/components/wind_zone_component.hpp).
 */

#include <runtime/components/component_types_areas.hpp>

#include <optional>
#include <string>

#include <core/ephemeris.hpp>
#include <runtime/components/save_component.hpp>
#include <runtime/components/streaming_source_component.hpp>
#include <runtime/components/time_of_day_component.hpp>
#include <runtime/components/wind_component.hpp>
#include <runtime/components/wind_zone_component.hpp>
#include <runtime/components/world_object_component.hpp>
#include <runtime/reflection.hpp>

namespace
{
    // A setting of a scene's wind, by member.
    template<typename V>
    void add_wind_field(runtime::type_builder<runtime::wind_component>& type,
                        const char* name,
                        V rendering_engine::wind_settings::*member)
    {
        type.field(
            name,
            [member](const runtime::wind_component& c) { return c.settings.*member; },
            [member](runtime::wind_component& c, const V& value) { c.settings.*member = value; });
    }

    void register_wind(runtime::type_registry& registry)
    {
        using rendering_engine::wind_settings;
        auto wind = registry.register_component<runtime::wind_component>("wind");
        add_wind_field(wind, "direction", &wind_settings::direction);
        add_wind_field(wind, "speed", &wind_settings::speed);
        add_wind_field(wind, "gust_strength", &wind_settings::gust_strength);
        add_wind_field(wind, "gust_size", &wind_settings::gust_size);
        add_wind_field(wind, "gust_turn", &wind_settings::gust_turn);
        add_wind_field(wind, "height_exponent", &wind_settings::height_exponent);
        add_wind_field(wind, "ground_height", &wind_settings::ground_height);
        add_wind_field(wind, "seed", &wind_settings::seed);
    }

    void register_wind_zone(runtime::type_registry& registry)
    {
        using zone = runtime::wind_zone_component;
        using runtime::wind_zone_shape;
        registry.register_component<zone>("wind_zone")
            .field("shape", &zone::shape)
            .enumerators({{"box", static_cast<int64_t>(wind_zone_shape::box)},
                          {"sphere", static_cast<int64_t>(wind_zone_shape::sphere)}})
            .field("half_extents", &zone::half_extents)
            .when([](const zone& z) { return z.shape == wind_zone_shape::box; })
            .field("radius", &zone::radius)
            .when([](const zone& z) { return z.shape == wind_zone_shape::sphere; })
            .field("falloff", &zone::falloff)
            .field("scale", &zone::scale)
            .field("turn", &zone::turn);
    }

    void register_time_of_day(runtime::type_registry& registry)
    {
        using component = runtime::time_of_day_component;
        // The date goes before the hours, which may carry it to the next day.
        registry.register_component<component>("time_of_day")
            .field(
                "date",
                [](const component& c) { return core::to_string(c.date()); },
                [](component& c, const std::string& text)
                {
                    const std::optional<core::calendar_date> date = core::parse_date(text);
                    return date.has_value() && c.set_date(*date);
                })
            .field("hours", &component::hours, &component::set_hours)
            .field(
                "latitude",
                [](const component& c) { return c.place().latitude; },
                [](component& c, double latitude) { return c.set_place({latitude, c.place().longitude}); })
            .field(
                "longitude",
                [](const component& c) { return c.place().longitude; },
                [](component& c, double longitude) { return c.set_place({c.place().latitude, longitude}); })
            .field("time_scale", &component::time_scale, &component::set_time_scale)
            .field("sun", &component::sun)
            .field("moon", &component::moon)
            .field("sun_intensity", &component::sun_intensity)
            .field("moon_intensity", &component::moon_intensity)
            .saved();
    }
} // namespace

void runtime::register_world_component_types(type_registry& registry)
{
    registry.register_component<runtime::save_component>("save")
        .field("id", &runtime::save_component::id)
        .field("transform", &runtime::save_component::transform)
        .field("active", &runtime::save_component::active);

    registry.register_component<runtime::streaming_source_component>("streaming_source")
        .field("radius", &runtime::streaming_source_component::radius)
        .field("activation_radius", &runtime::streaming_source_component::activation_radius)
        .field("priority", &runtime::streaming_source_component::priority);

    registry.register_component<runtime::world_object_component>("world_object")
        .field("grid", &runtime::world_object_component::grid)
        .field("always_loaded", &runtime::world_object_component::always_loaded)
        .field("data_layers", &runtime::world_object_component::data_layers);

    register_wind(registry);
    register_wind_zone(registry);
    register_time_of_day(registry);
}
