// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <runtime/components/nav_agent_component.hpp>

#include <utility>

#include <runtime/engine_services.hpp>
#include <runtime/node.hpp>

namespace runtime
{
    nav_agent_component::nav_agent_component() : m_state{std::make_unique<navigation::agent_state>()} {}

    nav_agent_component::nav_agent_component(const navigation::agent_settings& settings)
        : m_state{std::make_unique<navigation::agent_state>()}
    {
        m_state->settings = settings;
    }

    nav_agent_component::~nav_agent_component()
    {
        on_destroy();
    }

    nav_agent_component& nav_agent_component::operator=(nav_agent_component&& other) noexcept
    {
        if (this != &other)
        {
            on_destroy();
            m_state = std::move(other.m_state);
        }
        return *this;
    }

    void nav_agent_component::on_attach(node& owner)
    {
        const engine_services* services = services_of(owner);
        if (m_state == nullptr || services == nullptr || services->navigation == nullptr)
        {
            return;
        }
        m_state->active = owner.is_effective_active();
        services->navigation->add_agent(owner, *m_state);
    }

    void nav_agent_component::on_destroy()
    {
        if (m_state != nullptr && m_state->attached != nullptr)
        {
            m_state->attached->remove_agent(*m_state);
        }
    }

    void nav_agent_component::on_active_changed(node& /*owner*/, bool active)
    {
        if (m_state != nullptr)
        {
            m_state->active = active;
        }
    }

    const navigation::agent_settings& nav_agent_component::settings() const noexcept
    {
        return m_state->settings;
    }

    void nav_agent_component::set_settings(const navigation::agent_settings& settings)
    {
        m_state->settings = settings;
        m_state->settings_dirty = true;
    }

    float nav_agent_component::radius() const noexcept
    {
        return m_state->settings.radius;
    }

    void nav_agent_component::set_radius(float radius)
    {
        m_state->settings.radius = radius;
        m_state->settings_dirty = true;
    }

    float nav_agent_component::height() const noexcept
    {
        return m_state->settings.height;
    }

    void nav_agent_component::set_height(float height)
    {
        m_state->settings.height = height;
        m_state->settings_dirty = true;
    }

    float nav_agent_component::max_speed() const noexcept
    {
        return m_state->settings.max_speed;
    }

    void nav_agent_component::set_max_speed(float speed)
    {
        m_state->settings.max_speed = speed;
        m_state->settings_dirty = true;
    }

    float nav_agent_component::max_acceleration() const noexcept
    {
        return m_state->settings.max_acceleration;
    }

    void nav_agent_component::set_max_acceleration(float acceleration)
    {
        m_state->settings.max_acceleration = acceleration;
        m_state->settings_dirty = true;
    }

    bool nav_agent_component::avoid_others() const noexcept
    {
        return m_state->settings.avoid_others;
    }

    void nav_agent_component::set_avoid_others(bool avoid)
    {
        m_state->settings.avoid_others = avoid;
        m_state->settings_dirty = true;
    }

    const navigation::query_filter& nav_agent_component::filter() const noexcept
    {
        return m_state->settings.filter;
    }

    void nav_agent_component::set_filter(const navigation::query_filter& filter)
    {
        m_state->settings.filter = filter;
        m_state->settings_dirty = true;
    }

    bool nav_agent_component::flying() const noexcept
    {
        return m_state->settings.flying;
    }

    void nav_agent_component::set_flying(bool flying)
    {
        m_state->settings.flying = flying;
        m_state->settings_dirty = true;
        m_state->destination_dirty = m_state->destination_dirty || m_state->has_destination;
    }

    void nav_agent_component::set_destination(const core::math::dvec3& destination)
    {
        m_state->destination = destination;
        m_state->has_destination = true;
        ++m_state->destination_changes;
        m_state->destination_dirty = true;
        m_state->arrived = false;
    }

    void nav_agent_component::stop()
    {
        m_state->has_destination = false;
        ++m_state->destination_changes;
        m_state->destination_dirty = true;
        m_state->arrived = false;
    }

    core::math::dvec3 nav_agent_component::destination() const noexcept
    {
        return m_state->destination;
    }

    bool nav_agent_component::has_destination() const noexcept
    {
        return m_state->has_destination;
    }

    std::uint64_t nav_agent_component::destination_changes() const noexcept
    {
        return m_state->destination_changes;
    }

    bool nav_agent_component::arrived() const noexcept
    {
        return m_state->arrived;
    }

    core::math::vec3 nav_agent_component::velocity() const noexcept
    {
        return m_state->velocity;
    }

    bool nav_agent_component::on_mesh() const noexcept
    {
        return m_state->crowd_index >= 0;
    }

    bool nav_agent_component::on_unloaded_ground() const noexcept
    {
        return m_state->on_unloaded_ground;
    }
} // namespace runtime
