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

#include <cmath>
#include <cstdint>
#include <initializer_list>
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
    core::input_simulator* const simulator = host.input_simulator.get();
    const script_host::state* owner = &host;
    // Every call is made for the behaviour running it, which holds what it presses until it lets go or goes
    // (script_host::state::drop_listeners), or else for the caller running it (a behaviour tree's Lua leaf, which
    // lets go as it goes); what nothing owns (a utility input's call) is let go of as the host quits.
    const auto simulator_for = [simulator, owner]() -> core::input_simulator&
    {
        const void* holder = owner->running != nullptr ? static_cast<const void*>(owner->running) : owner->caller;
        simulator->set_owner(reinterpret_cast<core::input_simulator::owner_id>(holder));
        return *simulator;
    };
    const auto finite = [](const char* call, std::initializer_list<float> values)
    {
        for (const float value : values)
        {
            if (!std::isfinite(value))
            {
                raise(std::string{"input.simulate."} + call + ": a value is not a finite number");
            }
        }
    };
    sol::table input = host.lua["input"];
    sol::table simulate = host.lua.create_table();
    input["simulate"] = simulate;

    simulate["press"] = [simulator_for](const std::string& control, sol::optional<std::uint32_t> gamepad)
    {
        return simulator_for().set_control(
            control_of("press", control), true, gamepad.has_value() ? *gamepad : std::optional<std::uint32_t>{});
    };
    simulate["release"] = [simulator_for](const std::string& control, sol::optional<std::uint32_t> gamepad)
    {
        return simulator_for().set_control(
            control_of("release", control), false, gamepad.has_value() ? *gamepad : std::optional<std::uint32_t>{});
    };
    simulate["axis"] = [simulator_for, finite](const std::string& axis, float value, std::uint32_t gamepad)
    {
        std::optional<core::axis_binding> binding = core::parse_axis_binding(axis);
        if (!binding || binding->source != core::axis_source::gamepad_axis)
        {
            raise("input.simulate.axis: '" + axis + "' is not a gamepad axis such as \"gamepad_axis:left_x\"");
        }
        finite("axis", {value});
        return simulator_for().set_axis(gamepad, binding->gamepad_axis_value, value);
    };
    simulate["text"] = [simulator_for](const std::string& text) { simulator_for().type_text(text); };
    simulate["mouse_move"] = [simulator_for, owner, finite](float x, float y)
    {
        finite("mouse_move", {x, y});
        simulator_for().move_mouse(window_point(owner->window, core::math::vec2{x, y}));
    };
    simulate["wheel"] = [simulator_for, finite](float dx, float dy)
    {
        finite("wheel", {dx, dy});
        simulator_for().turn_wheel(core::math::vec2{dx, dy});
    };
    simulate["connect_gamepad"] = [simulator_for](const sol::optional<std::string>& family)
    {
        const std::string name = family.value_or("xbox");
        const std::optional<core::gamepad_family> parsed = core::parse_gamepad_family(name);
        if (!parsed)
        {
            raise("input.simulate.connect_gamepad: '" + name +
                  "' is not a gamepad family: \"xbox\", \"playstation\", \"nintendo\" or \"gamepad\"");
        }
        return simulator_for().connect_gamepad(*parsed);
    };
    simulate["disconnect_gamepad"] = [simulator_for](std::uint32_t gamepad)
    { return simulator_for().disconnect_gamepad(gamepad); };
}
