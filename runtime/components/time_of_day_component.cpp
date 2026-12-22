// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <runtime/components/time_of_day_component.hpp>

#include <algorithm>
#include <cmath>
#include <numbers>

#include <core/math/math.hpp>
#include <core/string_id.hpp>
#include <rendering_engine/lighting/light.hpp>
#include <rendering_engine/render_world.hpp>
#include <runtime/components/light_component.hpp>
#include <runtime/node.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_manager.hpp>

namespace
{
    // The altitudes, in degrees, between which a setting body goes out: its centre when its upper edge
    // reaches the horizon, and when its lower edge does.
    constexpr double body_set = core::sunrise_altitude;
    constexpr double body_risen = core::sunrise_altitude + 32.0 / 60.0;
    // Astronomical twilight: below it the sun no longer lights the sky.
    constexpr double twilight_begins = -12.0;
    constexpr double twilight_ends = -18.0;

    double smooth_step(double low, double high, double value) noexcept
    {
        const double t = std::clamp((value - low) / (high - low), 0.0, 1.0);
        return t * t * (3.0 - 2.0 * t);
    }

    // The share of a body's light that comes through the clear air at @p altitude, against the zenith.
    double through_air(double altitude) noexcept
    {
        // Kasten and Young's relative air mass (1989), over an optical depth clear air has at the zenith.
        constexpr double optical_depth = 0.2;
        const double above = std::max(altitude, 0.0);
        const double sine = std::sin(above * std::numbers::pi / 180.0);
        const double air_mass = 1.0 / (sine + 0.50572 * std::pow(above + 6.07995, -1.6364));
        return std::exp(-optical_depth * std::max(air_mass - 1.0, 0.0));
    }

    double sun_share(double altitude, bool atmosphere) noexcept
    {
        return atmosphere ? smooth_step(twilight_ends, twilight_begins, altitude)
                          : smooth_step(body_set, body_risen, altitude) * through_air(altitude);
    }

    double moon_share(const core::moon_position& moon, bool atmosphere) noexcept
    {
        const double risen = smooth_step(body_set, body_risen, moon.sky.altitude);
        return moon.illuminated_fraction * risen * (atmosphere ? 1.0 : through_air(moon.sky.altitude));
    }

    // Turns the light of the node of @p where named @p name to shine from @p toward, at @p intensity.
    void aim_light(runtime::scene& where, const std::string& name, const core::math::vec3& toward, double intensity)
    {
        runtime::node* target = name.empty() ? nullptr : where.find(core::string_id{name});
        const auto* component = target != nullptr ? target->get_component<runtime::light_component>() : nullptr;
        rendering_engine::light* light = component != nullptr ? component->get() : nullptr;
        if (light == nullptr)
        {
            return;
        }
        light->intensity = static_cast<float>(intensity);

        // Turned only once the body has moved, so a held time leaves the node's subtree settled.
        constexpr float moved = 1e-6f;
        const core::math::dmat4& world = target->world_matrix();
        const core::math::vec3 forward = core::math::dvec3{world.m[0], world.m[1], world.m[2]};
        if (core::math::length(core::math::normalize(forward) + toward) > moved)
        {
            target->look_at(target->world_position() - core::math::dvec3{toward});
        }
    }
} // namespace

namespace runtime
{
    bool time_of_day_component::set_time_scale(double scale) noexcept
    {
        if (!std::isfinite(scale) || scale < 0.0)
        {
            return false;
        }
        m_time_scale = scale;
        return true;
    }

    bool time_of_day_component::set_unix_time(double unix_time) noexcept
    {
        if (!(unix_time >= core::first_unix_time && unix_time <= core::last_unix_time))
        {
            return false;
        }
        m_unix_time = unix_time;
        return true;
    }

    bool time_of_day_component::set_date(const core::calendar_date& date) noexcept
    {
        return core::is_valid(date) && set_unix_time(core::unix_time_of(date) + core::seconds_of_day(m_unix_time));
    }

    bool time_of_day_component::set_hours(double hours) noexcept
    {
        return hours >= 0.0 && hours <= 24.0 && set_unix_time(core::unix_time_of(date()) + hours * 3600.0);
    }

    bool time_of_day_component::set_place(const core::geographic_place& place) noexcept
    {
        if (!(std::abs(place.latitude) <= 90.0 && std::abs(place.longitude) <= 180.0))
        {
            return false;
        }
        m_place = place;
        return true;
    }

    void time_of_day_component::tick(node& owner, double game_seconds)
    {
        m_unix_time = std::min(m_unix_time + game_seconds * m_time_scale, core::last_unix_time);

        scene* where = owner.scene();
        if (where == nullptr)
        {
            return;
        }
        const rendering_engine::render_world* world = where->world();
        const bool atmosphere = world != nullptr && world->atmosphere().enabled;
        const core::sky_position sun_now = sun_position();
        aim_light(*where, sun, sun_now.direction, sun_intensity * sun_share(sun_now.altitude, atmosphere));
        const core::moon_position moon_now = moon_position();
        aim_light(*where, moon, moon_now.sky.direction, moon_intensity * moon_share(moon_now, atmosphere));
    }

    void tick_times_of_day(scene_manager& scenes, double game_seconds)
    {
        for (std::size_t index = 0; index < scenes.scene_count(); ++index)
        {
            scene& each = scenes.scene_at(index);
            if (!scenes.is_enabled(each))
            {
                continue;
            }
            each.each<time_of_day_component>(
                [game_seconds](node& owner, time_of_day_component& time_of_day)
                {
                    if (owner.is_effective_active() && !owner.is_destroy_pending())
                    {
                        time_of_day.tick(owner, game_seconds);
                    }
                });
        }
    }

    time_of_day_component* find_time_of_day(scene_manager& scenes)
    {
        time_of_day_component* found = nullptr;
        for (std::size_t index = 0; index < scenes.scene_count() && found == nullptr; ++index)
        {
            scene& each = scenes.scene_at(index);
            if (!scenes.is_enabled(each))
            {
                continue;
            }
            each.each<time_of_day_component>(
                [&found](node& owner, time_of_day_component& time_of_day)
                {
                    if (found == nullptr && owner.is_effective_active() && !owner.is_destroy_pending())
                    {
                        found = &time_of_day;
                    }
                });
        }
        return found;
    }
} // namespace runtime
