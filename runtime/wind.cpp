// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <runtime/wind.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <vector>

#include <core/time.hpp>
#include <rendering_engine/render_world.hpp>
#include <runtime/components/wind_component.hpp>
#include <runtime/components/wind_zone_component.hpp>
#include <runtime/node.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_manager.hpp>

void runtime::wind_system::update(scene_manager& scenes, double time)
{
    m_time = time;
    m_component.reset();
    m_field.zones.clear();
    for (std::size_t index = 0; index < scenes.scene_count(); ++index)
    {
        scene& target = scenes.scene_at(index);
        target.each_visited<wind_component>(
            [this](node&, wind_component& wind)
            {
                if (!m_component.has_value())
                {
                    m_component = wind.settings;
                }
            });
        target.each_visited<wind_zone_component>([this](node& owner, wind_zone_component& zone)
                                                 { m_field.zones.push_back(zone.in_world(owner)); });
    }
    apply();
}

void runtime::wind_system::set(const rendering_engine::wind_settings& settings)
{
    m_set = settings;
    apply();
}

void runtime::wind_system::clear()
{
    m_set.reset();
    apply();
}

void runtime::wind_system::apply()
{
    if (m_set.has_value())
    {
        m_field.set(*m_set, m_time);
    }
    else if (m_component.has_value())
    {
        m_field.set(*m_component, m_time);
    }
    else
    {
        m_field.stop();
    }
}

core::math::vec3 runtime::wind_system::at(const core::math::dvec3& position) const
{
    return at(position, m_time);
}

core::math::vec3 runtime::wind_system::at(const core::math::dvec3& position, double time) const
{
    return rendering_engine::wind_at(m_field, position, time);
}

float runtime::wind_system::level(const core::math::dvec3& position) const
{
    return rendering_engine::wind_level(at(position));
}

void runtime::extract_wind(scene_manager& scenes, wind_system& wind, const core::time& clock)
{
    wind.update(scenes, clock.fixed_time());
    const double drawn =
        std::fmax(0.0, clock.fixed_time() - (1.0 - clock.interpolation_alpha()) * clock.fixed_delta_time());
    std::vector<rendering_engine::render_world*> given;
    for (std::size_t index = 0; index < scenes.scene_count(); ++index)
    {
        rendering_engine::render_world* world = scenes.scene_at(index).world();
        if (world == nullptr || std::find(given.begin(), given.end(), world) != given.end())
        {
            continue;
        }
        given.push_back(world);
        world->set_wind(wind.field(), drawn);
    }
}
