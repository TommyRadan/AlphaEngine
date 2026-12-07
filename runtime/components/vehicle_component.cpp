// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#define LOG_CATEGORY "physics"

#include <runtime/components/vehicle_component.hpp>

#include <algorithm>
#include <utility>

#include <core/log.hpp>
#include <runtime/engine_services.hpp>
#include <runtime/node.hpp>
#include <runtime/physics/physics_world.hpp>

namespace runtime
{
    vehicle_component::vehicle_component() : m_state{std::make_unique<physics::vehicle_state>()} {}

    vehicle_component::vehicle_component(const physics::vehicle_settings& settings) : vehicle_component()
    {
        m_state->settings = settings;
    }

    vehicle_component::~vehicle_component()
    {
        release();
    }

    vehicle_component& vehicle_component::operator=(vehicle_component&& other) noexcept
    {
        if (this != &other)
        {
            release();
            m_state = std::move(other.m_state);
        }
        return *this;
    }

    void vehicle_component::release()
    {
        // on_destroy has normally unregistered already; this covers a
        // component dropped without it.
        if (m_state != nullptr && m_state->attached != nullptr)
        {
            m_state->attached->detach(*m_state);
        }
    }

    physics::vehicle_state& vehicle_component::state()
    {
        if (m_state == nullptr)
        {
            m_state = std::make_unique<physics::vehicle_state>();
        }
        return *m_state;
    }

    const physics::vehicle_state& vehicle_component::state() const
    {
        static const physics::vehicle_state empty{};
        return m_state != nullptr ? *m_state : empty;
    }

    void vehicle_component::on_attach(node& owner)
    {
        const engine_services* services = services_of(owner);
        physics::world* world = services != nullptr ? services->physics : nullptr;
        if (world == nullptr)
        {
            LOG_WRN("runtime::vehicle_component: the engine has no physics world; the vehicle is not made");
            return;
        }
        world->attach(owner, state());
    }

    void vehicle_component::on_destroy()
    {
        release();
    }

    void vehicle_component::on_active_changed(node& /*owner*/, bool active)
    {
        physics::vehicle_state& current = state();
        current.active = active;
        if (current.attached != nullptr)
        {
            current.attached->refresh_active(current);
        }
    }

    const physics::vehicle_settings& vehicle_component::settings() const
    {
        return state().settings;
    }

    void vehicle_component::set_settings(const physics::vehicle_settings& settings)
    {
        state().settings = settings;
    }

    const physics::vehicle_input& vehicle_component::input() const
    {
        return state().input;
    }

    void vehicle_component::set_input(const physics::vehicle_input& input)
    {
        state().input = input;
    }

    void vehicle_component::set_input(float throttle, float steering, float brake, float handbrake)
    {
        physics::vehicle_input& input = state().input;
        input.throttle = throttle;
        input.steering = steering;
        input.brake = brake;
        input.handbrake = handbrake;
    }

    void vehicle_component::set_throttle(float throttle)
    {
        state().input.throttle = throttle;
    }

    void vehicle_component::set_steering(float steering)
    {
        state().input.steering = steering;
    }

    void vehicle_component::set_brake(float brake)
    {
        state().input.brake = brake;
    }

    void vehicle_component::set_handbrake(float handbrake)
    {
        state().input.handbrake = handbrake;
    }

    void vehicle_component::set_gear(int gear)
    {
        state().input.gear = gear;
    }

    bool vehicle_component::is_simulated() const
    {
        return state().simulated;
    }

    float vehicle_component::forward_speed() const
    {
        return state().forward_speed;
    }

    float vehicle_component::engine_rpm() const
    {
        return state().engine_rpm;
    }

    int vehicle_component::gear() const
    {
        return state().gear;
    }

    std::size_t vehicle_component::wheel_count() const
    {
        return state().settings.wheel_count();
    }

    physics::vehicle_wheel_state vehicle_component::wheel(std::size_t index) const
    {
        const physics::vehicle_state& current = state();
        return index < current.wheels.size() ? current.wheels[index] : physics::vehicle_wheel_state{};
    }

    std::size_t vehicle_component::wheels_in_contact() const
    {
        const physics::vehicle_state& current = state();
        return static_cast<std::size_t>(std::count_if(current.wheels.begin(),
                                                      current.wheels.end(),
                                                      [](const physics::vehicle_wheel_state& w) { return w.contact; }));
    }
} // namespace runtime
