// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#define LOG_CATEGORY "physics"

#include <runtime/components/joint_component.hpp>

#include <utility>

#include <core/log.hpp>
#include <runtime/engine_services.hpp>
#include <runtime/node.hpp>
#include <runtime/physics/physics_world.hpp>

namespace runtime
{
    joint_component::joint_component() : m_state{std::make_unique<physics::joint_state>()} {}

    joint_component::joint_component(const physics::joint_settings& settings) : joint_component()
    {
        m_state->settings = settings;
    }

    joint_component::~joint_component()
    {
        release();
    }

    joint_component& joint_component::operator=(joint_component&& other) noexcept
    {
        if (this != &other)
        {
            release();
            m_state = std::move(other.m_state);
        }
        return *this;
    }

    void joint_component::release()
    {
        // on_destroy has normally unregistered already; this covers a
        // component dropped without it.
        if (m_state != nullptr && m_state->attached != nullptr)
        {
            m_state->attached->detach(*m_state);
        }
    }

    physics::joint_state& joint_component::state()
    {
        if (m_state == nullptr)
        {
            m_state = std::make_unique<physics::joint_state>();
        }
        return *m_state;
    }

    const physics::joint_state& joint_component::state() const
    {
        static const physics::joint_state empty{};
        return m_state != nullptr ? *m_state : empty;
    }

    void joint_component::on_attach(node& owner)
    {
        const engine_services* services = services_of(owner);
        physics::world* world = services != nullptr ? services->physics : nullptr;
        if (world == nullptr)
        {
            LOG_WRN("runtime::joint_component: the engine has no physics world; the joint is not made");
            return;
        }
        world->attach(owner, state());
    }

    void joint_component::on_destroy()
    {
        release();
    }

    void joint_component::on_active_changed(node& /*owner*/, bool active)
    {
        physics::joint_state& current = state();
        current.active = active;
        if (current.attached != nullptr)
        {
            current.attached->refresh_active(current);
        }
    }

    physics::joint_settings joint_component::settings() const
    {
        return state().settings;
    }

    void joint_component::set_settings(const physics::joint_settings& settings)
    {
        state().settings = settings;
    }

    physics::joint_type joint_component::type() const
    {
        return state().settings.type;
    }

    void joint_component::set_type(physics::joint_type type)
    {
        state().settings.type = type;
    }

    const std::string& joint_component::connected() const
    {
        return state().settings.connected;
    }

    void joint_component::set_connected(std::string name)
    {
        physics::joint_state& current = state();
        current.settings.connected = std::move(name);
        current.connected_node = node_handle{};
    }

    node* joint_component::connected_node() const
    {
        return state().connected_node.get();
    }

    void joint_component::set_connected_node(node* target)
    {
        physics::joint_state& current = state();
        current.connected_node = target != nullptr ? target->handle() : node_handle{};
        current.settings.connected = target != nullptr ? std::string{target->name().c_str()} : std::string{};
    }

    core::math::vec3 joint_component::anchor() const
    {
        return state().settings.anchor;
    }

    void joint_component::set_anchor(const core::math::vec3& anchor)
    {
        state().settings.anchor = anchor;
    }

    core::math::vec3 joint_component::axis() const
    {
        return state().settings.axis;
    }

    void joint_component::set_axis(const core::math::vec3& axis)
    {
        state().settings.axis = axis;
    }

    void joint_component::set_limits(float min, float max)
    {
        physics::joint_settings& settings = state().settings;
        settings.limits_enabled = true;
        settings.limit_min = min;
        settings.limit_max = max;
    }

    physics::motor_mode joint_component::motor() const
    {
        return state().settings.motor;
    }

    void joint_component::set_motor(physics::motor_mode mode, float target)
    {
        physics::joint_settings& settings = state().settings;
        settings.motor = mode;
        settings.motor_target = target;
    }

    float joint_component::motor_target() const
    {
        return state().settings.motor_target;
    }

    void joint_component::set_motor_target(float target)
    {
        state().settings.motor_target = target;
    }

    void joint_component::set_motor_target_rotation(const core::math::quat& rotation)
    {
        state().settings.motor_target_rotation = rotation;
    }

    void joint_component::set_motor_target_angular_velocity(const core::math::vec3& degrees_per_second)
    {
        state().settings.motor_target_angular_velocity = degrees_per_second;
    }

    void joint_component::set_motor_target_position(const core::math::vec3& position)
    {
        state().settings.motor_target_position = position;
    }

    void joint_component::set_motor_target_velocity(const core::math::vec3& velocity)
    {
        state().settings.motor_target_velocity = velocity;
    }

    bool joint_component::is_simulated() const
    {
        return state().simulated;
    }

    float joint_component::position() const
    {
        return state().position;
    }

    core::math::quat joint_component::rotation() const
    {
        return state().rotation;
    }
} // namespace runtime
