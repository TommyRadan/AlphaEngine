// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file app_suspension.hpp
 * @brief Whether the game is suspended, from the window's events: a window
 *        hidden (a browser tab in the background) or minimised, or an
 *        application the OS sent to the background.
 */

#pragma once

#include <cstdint>
#include <optional>

namespace platform
{
    /**
     * @brief Follows the SDL events that hide, minimise or background the
     *        game and those that bring it back; the game is suspended while
     *        any of the three holds. Pure, so the unit tests drive it with
     *        event types alone.
     */
    class suspension_tracker
    {
    public:
        /**
         * @brief Takes an SDL event's type (@c SDL_Event::type).
         * @return The new state, @c true for suspended, when the event
         *         changed it; @c std::nullopt otherwise.
         */
        std::optional<bool> on_event(std::uint32_t type) noexcept;

        /** @brief Whether the game is suspended now. */
        bool suspended() const noexcept;

    private:
        bool m_hidden{false};
        bool m_minimized{false};
        bool m_background{false};
    };
} // namespace platform
