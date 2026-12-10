// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <platform/screen_keyboard.hpp>

#include <string>

#include <core/event.hpp>
#include <core/event_engine.hpp>

namespace platform
{
    void emit_screen_keyboard_text(std::string_view typed, core::event_bus& bus)
    {
        std::string run;
        const auto emit_run = [&]
        {
            if (!run.empty())
            {
                core::text_input text{};
                text.m_text = std::move(run);
                bus.emit<core::text_input>(std::move(text));
                run.clear();
            }
        };
        for (const char c : typed)
        {
            if (c == '\b' || c == '\r')
            {
                emit_run();
                const core::key_code key = c == '\b' ? core::key_code::backspace : core::key_code::enter;
                bus.emit<core::key_down>(core::key_down{key, key});
                bus.emit<core::key_up>(core::key_up{key, key});
                continue;
            }
            run.push_back(c);
        }
        emit_run();
    }
} // namespace platform
