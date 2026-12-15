// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <core/input_simulation.hpp>

#include <algorithm>
#include <cmath>
#include <utility>

#include <core/event_engine.hpp>

namespace core
{
    std::optional<gamepad_family> parse_gamepad_family(std::string_view name)
    {
        if (name == "xbox")
        {
            return gamepad_family::xbox;
        }
        if (name == "playstation")
        {
            return gamepad_family::playstation;
        }
        if (name == "nintendo")
        {
            return gamepad_family::nintendo;
        }
        if (name == "gamepad" || name == "unknown")
        {
            return gamepad_family::unknown;
        }
        return std::nullopt;
    }

    input_simulator::input_simulator(event_bus& bus) : m_bus(&bus) {}

    namespace
    {
        bool same_control(const auto& a, const auto& b)
        {
            if (a.source != b.source || a.gamepad != b.gamepad)
            {
                return false;
            }
            switch (a.source)
            {
            case action_source::key:
                return a.key == b.key;
            case action_source::mouse_button:
                return a.mouse == b.mouse;
            case action_source::gamepad_button:
                return a.button == b.button;
            case action_source::gamepad_axis:
                return a.axis == b.axis;
            }
            return false;
        }
    } // namespace

    void input_simulator::hold(const held_control& control, bool held)
    {
        std::erase_if(m_held, [&control](const held_control& entry) { return same_control(entry, control); });
        if (held)
        {
            m_held.push_back(control);
        }
    }

    // Queues the event that lets go of a held control, or brings its axis back to rest.
    void input_simulator::let_go(const held_control& control)
    {
        switch (control.source)
        {
        case action_source::key:
            m_bus->enqueue<key_up>(key_up{control.key, control.key});
            break;
        case action_source::mouse_button:
            m_bus->enqueue<mouse_key_up>(mouse_key_up{control.mouse, m_mouse.x, m_mouse.y, false});
            break;
        case action_source::gamepad_button:
            m_bus->enqueue<gamepad_button>(gamepad_button{control.gamepad, control.button, false});
            break;
        case action_source::gamepad_axis:
            m_bus->enqueue<gamepad_axis>(gamepad_axis{control.gamepad, control.axis, 0.0f});
            break;
        }
    }

    bool input_simulator::set_control(const action_binding& binding, bool pressed, std::optional<std::uint32_t> gamepad)
    {
        held_control control;
        control.source = binding.source;
        control.owner = m_owner;
        switch (binding.source)
        {
        case action_source::key:
            control.key = binding.key_value;
            if (pressed)
            {
                m_bus->enqueue<key_down>(key_down{binding.key_value, binding.key_value, false});
            }
            else
            {
                m_bus->enqueue<key_up>(key_up{binding.key_value, binding.key_value});
            }
            hold(control, pressed);
            return true;
        case action_source::mouse_button:
            control.mouse = binding.mouse_value;
            if (pressed)
            {
                m_bus->enqueue<mouse_key_down>(mouse_key_down{binding.mouse_value, m_mouse.x, m_mouse.y, false});
            }
            else
            {
                m_bus->enqueue<mouse_key_up>(mouse_key_up{binding.mouse_value, m_mouse.x, m_mouse.y, false});
            }
            hold(control, pressed);
            return true;
        case action_source::gamepad_button:
            if (!gamepad || !is_connected(*gamepad))
            {
                return false;
            }
            control.button = binding.gamepad_button_value;
            control.gamepad = *gamepad;
            m_bus->enqueue<gamepad_button>(gamepad_button{*gamepad, binding.gamepad_button_value, pressed});
            hold(control, pressed);
            return true;
        case action_source::gamepad_axis:
            if (!gamepad)
            {
                return false;
            }
            return set_axis(*gamepad,
                            binding.gamepad_axis_value,
                            !pressed ? 0.0f : (binding.sign == axis_sign::positive ? 1.0f : -1.0f));
        }
        return false;
    }

    bool input_simulator::set_axis(std::uint32_t gamepad, gamepad_axis_code axis, float value)
    {
        if (!is_connected(gamepad) || axis == gamepad_axis_code::unknown || !std::isfinite(value))
        {
            return false;
        }
        const bool trigger = axis == gamepad_axis_code::left_trigger || axis == gamepad_axis_code::right_trigger;
        const float clamped = std::clamp(value, trigger ? 0.0f : -1.0f, 1.0f);
        m_bus->enqueue<gamepad_axis>(gamepad_axis{gamepad, axis, clamped});
        held_control control;
        control.source = action_source::gamepad_axis;
        control.axis = axis;
        control.gamepad = gamepad;
        control.owner = m_owner;
        hold(control, clamped != 0.0f);
        return true;
    }

    void input_simulator::type_text(std::string text)
    {
        m_bus->enqueue<text_input>(text_input{std::move(text)});
    }

    bool input_simulator::move_mouse(core::math::vec2 position)
    {
        if (!std::isfinite(position.x) || !std::isfinite(position.y))
        {
            return false;
        }
        const core::math::vec2 delta = position - m_mouse;
        m_mouse = position;
        m_bus->enqueue<mouse_move>(mouse_move{delta.x, delta.y, position.x, position.y, false});
        return true;
    }

    bool input_simulator::turn_wheel(core::math::vec2 delta)
    {
        if (!std::isfinite(delta.x) || !std::isfinite(delta.y))
        {
            return false;
        }
        m_bus->enqueue<mouse_wheel>(mouse_wheel{delta.x, delta.y, m_mouse.x, m_mouse.y});
        return true;
    }

    std::uint32_t input_simulator::connect_gamepad(gamepad_family family)
    {
        const std::uint32_t id = m_next_gamepad++;
        m_gamepads.push_back(owned_gamepad{id, m_owner});
        // A device key of its own, so the input remembers the virtual pad's player as it does a real pad's.
        m_bus->enqueue<gamepad_connected>(gamepad_connected{id, "virtual:" + std::to_string(id), family});
        return id;
    }

    bool input_simulator::disconnect_gamepad(std::uint32_t gamepad)
    {
        const auto found = std::find_if(m_gamepads.begin(),
                                        m_gamepads.end(),
                                        [gamepad](const owned_gamepad& entry) { return entry.id == gamepad; });
        if (found == m_gamepads.end())
        {
            return false;
        }
        m_gamepads.erase(found);
        // The input lets go of what the pad held as it goes.
        std::erase_if(m_held,
                      [gamepad](const held_control& entry)
                      {
                          return entry.gamepad == gamepad && (entry.source == action_source::gamepad_button ||
                                                              entry.source == action_source::gamepad_axis);
                      });
        m_bus->enqueue<gamepad_disconnected>(gamepad_disconnected{gamepad});
        return true;
    }

    void input_simulator::release(owner_id owner)
    {
        std::vector<held_control> kept;
        for (const held_control& control : m_held)
        {
            if (control.owner == owner)
            {
                let_go(control);
            }
            else
            {
                kept.push_back(control);
            }
        }
        m_held = std::move(kept);
        std::vector<std::uint32_t> pads;
        for (const owned_gamepad& entry : m_gamepads)
        {
            if (entry.owner == owner)
            {
                pads.push_back(entry.id);
            }
        }
        for (const std::uint32_t pad : pads)
        {
            disconnect_gamepad(pad);
        }
    }

    void input_simulator::release_all()
    {
        for (const held_control& control : m_held)
        {
            let_go(control);
        }
        m_held.clear();
        while (!m_gamepads.empty())
        {
            disconnect_gamepad(m_gamepads.back().id);
        }
    }

    bool input_simulator::is_connected(std::uint32_t gamepad) const
    {
        return std::any_of(m_gamepads.begin(),
                           m_gamepads.end(),
                           [gamepad](const owned_gamepad& entry) { return entry.id == gamepad; });
    }
} // namespace core
