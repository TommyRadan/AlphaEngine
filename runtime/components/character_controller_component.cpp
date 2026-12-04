// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#define LOG_CATEGORY "physics"

#include <runtime/components/character_controller_component.hpp>

#include <utility>

#include <core/log.hpp>
#include <runtime/engine_services.hpp>
#include <runtime/physics/physics_world.hpp>

namespace runtime
{
    character_controller_component::character_controller_component()
        : m_state{std::make_unique<physics::character_state>()}
    {
    }

    character_controller_component::character_controller_component(const physics::character_settings& settings)
        : character_controller_component()
    {
        m_state->settings = settings;
    }

    character_controller_component::~character_controller_component()
    {
        release();
    }

    character_controller_component&
    character_controller_component::operator=(character_controller_component&& other) noexcept
    {
        if (this != &other)
        {
            release();
            m_state = std::move(other.m_state);
        }
        return *this;
    }

    void character_controller_component::release()
    {
        // on_destroy has normally unregistered already; this covers a
        // component dropped without it.
        if (m_state != nullptr && m_state->attached != nullptr)
        {
            m_state->attached->detach(*m_state);
        }
    }

    physics::character_state& character_controller_component::state()
    {
        if (m_state == nullptr)
        {
            m_state = std::make_unique<physics::character_state>();
        }
        return *m_state;
    }

    const physics::character_state& character_controller_component::state() const
    {
        static const physics::character_state empty{};
        return m_state != nullptr ? *m_state : empty;
    }

    void character_controller_component::on_attach(node& owner)
    {
        const engine_services* services = services_of(owner);
        physics::world* world = services != nullptr ? services->physics : nullptr;
        if (world == nullptr)
        {
            LOG_WRN("runtime::character_controller_component: the engine has no physics world; the character does "
                    "not move");
            return;
        }
        world->attach(owner, state());
    }

    void character_controller_component::on_destroy()
    {
        release();
    }

    void character_controller_component::on_active_changed(node& /*owner*/, bool active)
    {
        physics::character_state& current = state();
        current.active = active;
        if (current.attached != nullptr)
        {
            current.attached->refresh_active(current);
        }
    }

    physics::character_settings character_controller_component::settings() const
    {
        return state().settings;
    }

    void character_controller_component::set_settings(const physics::character_settings& settings)
    {
        state().settings = settings;
    }

    float character_controller_component::radius() const
    {
        return state().settings.radius;
    }

    void character_controller_component::set_radius(float radius)
    {
        state().settings.radius = radius;
    }

    float character_controller_component::height() const
    {
        return state().settings.height;
    }

    void character_controller_component::set_height(float height)
    {
        state().settings.height = height;
    }

    float character_controller_component::max_slope_angle() const
    {
        return state().settings.max_slope_angle;
    }

    void character_controller_component::set_max_slope_angle(float degrees)
    {
        state().settings.max_slope_angle = degrees;
    }

    float character_controller_component::step_height() const
    {
        return state().settings.step_height;
    }

    void character_controller_component::set_step_height(float height)
    {
        state().settings.step_height = height;
    }

    float character_controller_component::stick_to_floor() const
    {
        return state().settings.stick_to_floor;
    }

    void character_controller_component::set_stick_to_floor(float distance)
    {
        state().settings.stick_to_floor = distance;
    }

    float character_controller_component::mass() const
    {
        return state().settings.mass;
    }

    void character_controller_component::set_mass(float mass)
    {
        state().settings.mass = mass;
    }

    float character_controller_component::push_strength() const
    {
        return state().settings.push_strength;
    }

    void character_controller_component::set_push_strength(float newtons)
    {
        state().settings.push_strength = newtons;
    }

    float character_controller_component::gravity_scale() const
    {
        return state().settings.gravity_scale;
    }

    void character_controller_component::set_gravity_scale(float scale)
    {
        state().settings.gravity_scale = scale;
    }

    std::uint32_t character_controller_component::layer() const
    {
        return state().settings.layer;
    }

    void character_controller_component::set_layer(std::uint32_t layer)
    {
        state().settings.layer = layer;
    }

    void character_controller_component::move(const core::math::vec3& velocity)
    {
        state().move_velocity = velocity;
    }

    core::math::vec3 character_controller_component::move_velocity() const
    {
        return state().move_velocity;
    }

    void character_controller_component::jump(float speed)
    {
        physics::character_state& current = state();
        current.jump_speed = speed;
        current.jump_requested = true;
    }

    void character_controller_component::set_velocity(const core::math::vec3& velocity)
    {
        physics::character_state& current = state();
        current.set_velocity = velocity;
        current.velocity_set = true;
    }

    core::math::vec3 character_controller_component::velocity() const
    {
        return state().velocity;
    }

    physics::ground_state character_controller_component::ground_state() const
    {
        return state().ground;
    }

    bool character_controller_component::is_grounded() const
    {
        return state().ground == physics::ground_state::on_ground;
    }

    core::math::vec3 character_controller_component::ground_normal() const
    {
        return state().ground_normal;
    }

    core::math::vec3 character_controller_component::ground_velocity() const
    {
        return state().ground_velocity;
    }

    node* character_controller_component::ground_node() const
    {
        return state().ground_node.get();
    }
} // namespace runtime
