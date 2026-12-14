// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <core/input_simulation.hpp>

#include <algorithm>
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

    bool input_simulator::set_control(const action_binding& binding, bool pressed, std::optional<std::uint32_t> gamepad)
    {
        switch (binding.source)
        {
        case action_source::key:
            if (pressed)
            {
                m_bus->enqueue<key_down>(key_down{binding.key_value, binding.key_value, false});
            }
            else
            {
                m_bus->enqueue<key_up>(key_up{binding.key_value, binding.key_value});
            }
            return true;
        case action_source::mouse_button:
            if (pressed)
            {
                m_bus->enqueue<mouse_key_down>(mouse_key_down{binding.mouse_value, m_mouse.x, m_mouse.y, false});
            }
            else
            {
                m_bus->enqueue<mouse_key_up>(mouse_key_up{binding.mouse_value, m_mouse.x, m_mouse.y, false});
            }
            return true;
        case action_source::gamepad_button:
            if (!gamepad || !is_connected(*gamepad))
            {
                return false;
            }
            m_bus->enqueue<gamepad_button>(gamepad_button{*gamepad, binding.gamepad_button_value, pressed});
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
        if (!is_connected(gamepad) || axis == gamepad_axis_code::unknown)
        {
            return false;
        }
        const bool trigger = axis == gamepad_axis_code::left_trigger || axis == gamepad_axis_code::right_trigger;
        m_bus->enqueue<gamepad_axis>(gamepad_axis{gamepad, axis, std::clamp(value, trigger ? 0.0f : -1.0f, 1.0f)});
        return true;
    }

    void input_simulator::type_text(std::string text)
    {
        m_bus->enqueue<text_input>(text_input{std::move(text)});
    }

    void input_simulator::move_mouse(core::math::vec2 position)
    {
        const core::math::vec2 delta = position - m_mouse;
        m_mouse = position;
        m_bus->enqueue<mouse_move>(mouse_move{delta.x, delta.y, position.x, position.y, false});
    }

    void input_simulator::turn_wheel(core::math::vec2 delta)
    {
        m_bus->enqueue<mouse_wheel>(mouse_wheel{delta.x, delta.y, m_mouse.x, m_mouse.y});
    }

    std::uint32_t input_simulator::connect_gamepad(gamepad_family family)
    {
        const std::uint32_t id = m_next_gamepad++;
        m_gamepads.push_back(id);
        // A device key of its own, so the input remembers the virtual pad's player as it does a real pad's.
        m_bus->enqueue<gamepad_connected>(gamepad_connected{id, "virtual:" + std::to_string(id), family});
        return id;
    }

    bool input_simulator::disconnect_gamepad(std::uint32_t gamepad)
    {
        const auto found = std::find(m_gamepads.begin(), m_gamepads.end(), gamepad);
        if (found == m_gamepads.end())
        {
            return false;
        }
        m_gamepads.erase(found);
        m_bus->enqueue<gamepad_disconnected>(gamepad_disconnected{gamepad});
        return true;
    }

    void input_simulator::disconnect_all()
    {
        for (const std::uint32_t gamepad : m_gamepads)
        {
            m_bus->enqueue<gamepad_disconnected>(gamepad_disconnected{gamepad});
        }
        m_gamepads.clear();
    }

    bool input_simulator::is_connected(std::uint32_t gamepad) const
    {
        return std::find(m_gamepads.begin(), m_gamepads.end(), gamepad) != m_gamepads.end();
    }
} // namespace core
