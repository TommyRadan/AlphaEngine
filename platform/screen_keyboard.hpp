// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file screen_keyboard.hpp
 * @brief What a browser's on-screen keyboard typed, as the engine's events.
 */

#pragma once

#include <string_view>

namespace core
{
    struct event_bus;
}

namespace platform
{
    /**
     * @brief Emits what the on-screen keyboard gathered since the last frame
     *        (platform::window, the web build): each run of text as one
     *        @c core::text_input, and each @c '\\b' and @c '\\r' as a press
     *        and release of Backspace and Enter, in the order they were typed.
     */
    void emit_screen_keyboard_text(std::string_view typed, core::event_bus& bus);
} // namespace platform
