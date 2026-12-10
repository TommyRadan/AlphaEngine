// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file input.hpp
 * @brief Input and events: actions and axes polled from @c core::input, the raw input, window and quit events of @c
 * core::event_bus, and the @c core::subscription a listener holds.
 *
 * @par Stability
 * Unstable: may change in a minor release (app/CLAUDE.md).
 *
 * Part of the public API game code includes (alpha/alpha.hpp lists it all).
 */

#pragma once

#include <core/event_engine.hpp>
#include <core/input.hpp>
#include <core/subscription.hpp>

namespace alpha
{
    using core::action_binding;
    using core::axis_binding;
    using core::event_bus;
    using core::gamepad_axis_code;
    using core::gamepad_button_code;
    using core::input;
    using core::input_context;
    using core::key_code;
    using core::mouse_key_code;
    using core::subscription;
    using core::touch_point;

    // The events of the bus.
    using core::app_resumed;
    using core::app_suspended;
    using core::audio_unlocked;
    using core::engine_start;
    using core::engine_stop;
    using core::finger_down;
    using core::finger_motion;
    using core::finger_up;
    using core::gamepad_axis;
    using core::gamepad_button;
    using core::gamepad_connected;
    using core::gamepad_disconnected;
    using core::key_down;
    using core::key_up;
    using core::mouse_key_down;
    using core::mouse_key_up;
    using core::mouse_move;
    using core::mouse_wheel;
    using core::pointer_lock_lost;
    using core::quit_requested;
    using core::text_input;
    using core::window_close_requested;
    using core::window_focus;
    using core::window_fullscreen;
    using core::window_minimized;
    using core::window_resized;
} // namespace alpha
