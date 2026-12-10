// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <string>
#include <vector>

#include <core/event.hpp>
#include <core/event_engine.hpp>
#include <core/subscription.hpp>
#include <platform/screen_keyboard.hpp>

TEST_CASE("screen_keyboard: typed text arrives as text input, Backspace and Enter as key presses, in order")
{
    core::event_bus bus;
    std::vector<std::string> heard;
    const core::subscription text = bus.subscribe<core::text_input>([&](const core::text_input& event)
                                                                    { heard.push_back("text:" + event.m_text); });
    const core::subscription down = bus.subscribe<core::key_down>(
        [&](const core::key_down& event)
        { heard.push_back(event.m_key_code == core::key_code::backspace ? "down:backspace" : "down:enter"); });
    const core::subscription up = bus.subscribe<core::key_up>(
        [&](const core::key_up& event)
        { heard.push_back(event.m_key_code == core::key_code::backspace ? "up:backspace" : "up:enter"); });

    platform::emit_screen_keyboard_text("hé\bllo\r", bus);
    const std::vector<std::string> expected = {
        "text:hé", "down:backspace", "up:backspace", "text:llo", "down:enter", "up:enter"};
    CHECK(heard == expected);

    heard.clear();
    platform::emit_screen_keyboard_text("", bus);
    CHECK(heard.empty());
}
