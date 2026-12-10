// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <platform/app_suspension.hpp>

#include <SDL3/SDL_events.h>

namespace platform
{
    std::optional<bool> suspension_tracker::on_event(std::uint32_t type) noexcept
    {
        const bool before = suspended();
        switch (type)
        {
        case SDL_EVENT_WINDOW_HIDDEN:
            m_hidden = true;
            break;
        case SDL_EVENT_WINDOW_SHOWN:
            m_hidden = false;
            break;
        case SDL_EVENT_WINDOW_MINIMIZED:
            m_minimized = true;
            break;
        case SDL_EVENT_WINDOW_RESTORED:
        case SDL_EVENT_WINDOW_MAXIMIZED:
            // Maximizing a minimized window skips the restored event.
            m_minimized = false;
            break;
        case SDL_EVENT_WILL_ENTER_BACKGROUND:
        case SDL_EVENT_DID_ENTER_BACKGROUND:
            m_background = true;
            break;
        case SDL_EVENT_WILL_ENTER_FOREGROUND:
        case SDL_EVENT_DID_ENTER_FOREGROUND:
            m_background = false;
            break;
        default:
            return std::nullopt;
        }
        const bool after = suspended();
        if (after == before)
        {
            return std::nullopt;
        }
        return after;
    }

    bool suspension_tracker::suspended() const noexcept
    {
        return m_hidden || m_minimized || m_background;
    }
} // namespace platform
