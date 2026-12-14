// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file input_simulation_bindings.cpp
 * @brief The @c input.simulate table: keys, the mouse and virtual gamepads
 *        pressed by a script as a player presses them (core/input_simulation.hpp;
 *        runtime/scripting/lua_behavior.hpp lists the API).
 */

#define LOG_CATEGORY "script"

#include <runtime/scripting/lua_state.hpp>

#include <cstdint>
#include <memory>
#include <optional>
#include <string>

#include <core/input.hpp>
#include <core/input_simulation.hpp>
#include <platform/window.hpp>

namespace
{
    using runtime::scripting::raise;

    core::action_binding control_of(const char* call, const std::string& text)
    {
        std::optional<core::action_binding> binding = core::parse_action_binding(text);
        if (!binding)
        {
            raise(std::string{"input.simulate."} + call + ": '" + text +
                  "' is not a binding string such as \"key:down\", \"mouse_button:left\" or "
                  "\"gamepad_button:south\"");
        }
        return *binding;
    }

    // A point of the drawable, in pixels as the UI places its widgets, in the window coordinates the mouse's
    // events carry; as it is without an open window.
    core::math::vec2 window_point(const platform::window* window, core::math::vec2 pixels)
    {
        if (window == nullptr || !window->is_open())
        {
            return pixels;
        }
        const platform::window_extent points = window->size();
        const platform::window_extent drawable = window->pixel_size();
        if (points.width == 0 || points.height == 0 || drawable.width == 0 || drawable.height == 0)
        {
            return pixels;
        }
        // window_to_pixels' inverse: the drawable's pixels per point along each axis.
        return core::math::vec2{pixels.x * static_cast<float>(points.width) / static_cast<float>(drawable.width),
                                pixels.y * static_cast<float>(points.height) / static_cast<float>(drawable.height)};
    }
} // namespace

void runtime::scripting::bind_input_simulation(script_host::state& host)
{
    if (host.events == nullptr)
    {
        return;
    }
    host.input_simulator = std::make_unique<core::input_simulator>(*host.events);
    core::input_simulator* simulator = host.input_simulator.get();
    const script_host::state* owner = &host;
    sol::table input = host.lua["input"];
    sol::table simulate = host.lua.create_table();
    input["simulate"] = simulate;

    simulate["press"] = [simulator](const std::string& control, sol::optional<std::uint32_t> gamepad)
    {
        return simulator->set_control(
            control_of("press", control), true, gamepad.has_value() ? *gamepad : std::optional<std::uint32_t>{});
    };
    simulate["release"] = [simulator](const std::string& control, sol::optional<std::uint32_t> gamepad)
    {
        return simulator->set_control(
            control_of("release", control), false, gamepad.has_value() ? *gamepad : std::optional<std::uint32_t>{});
    };
    simulate["axis"] = [simulator](const std::string& axis, float value, std::uint32_t gamepad)
    {
        std::optional<core::axis_binding> binding = core::parse_axis_binding(axis);
        if (!binding || binding->source != core::axis_source::gamepad_axis)
        {
            raise("input.simulate.axis: '" + axis + "' is not a gamepad axis such as \"gamepad_axis:left_x\"");
        }
        return simulator->set_axis(gamepad, binding->gamepad_axis_value, value);
    };
    simulate["text"] = [simulator](const std::string& text) { simulator->type_text(text); };
    simulate["mouse_move"] = [simulator, owner](float x, float y)
    { simulator->move_mouse(window_point(owner->window, core::math::vec2{x, y})); };
    simulate["wheel"] = [simulator](float dx, float dy) { simulator->turn_wheel(core::math::vec2{dx, dy}); };
    simulate["connect_gamepad"] = [simulator](const sol::optional<std::string>& family)
    {
        const std::string name = family.value_or("xbox");
        const std::optional<core::gamepad_family> parsed = core::parse_gamepad_family(name);
        if (!parsed)
        {
            raise("input.simulate.connect_gamepad: '" + name +
                  "' is not a gamepad family: \"xbox\", \"playstation\", \"nintendo\" or \"gamepad\"");
        }
        return simulator->connect_gamepad(*parsed);
    };
    simulate["disconnect_gamepad"] = [simulator](std::uint32_t gamepad)
    { return simulator->disconnect_gamepad(gamepad); };
}
