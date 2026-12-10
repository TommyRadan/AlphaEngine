// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file pointer_lock.hpp
 * @brief Tells a pointer lock the user left (Escape, the browser's own UI)
 *        from one the engine let go of, for relative mouse mode in a
 *        browser.
 */

#pragma once

namespace platform
{
    /**
     * @brief Follows, once a frame, whether relative mouse mode is asked for
     *        and whether the pointer is locked. A browser locks the pointer
     *        only from within a user gesture, so a lock asked for may be
     *        pending a while; a lock that was held and is gone while still
     *        asked for was left by the user. Pure, so the unit tests drive it
     *        with the two flags alone.
     */
    class pointer_lock_tracker
    {
    public:
        /**
         * @brief Takes this frame's state.
         * @param wanted Whether relative mouse mode is asked for.
         * @param locked Whether the pointer is locked now.
         * @return true once when a held lock was lost while still asked for:
         *         the caller turns relative mouse mode off and tells the game.
         */
        bool update(bool wanted, bool locked) noexcept;

    private:
        bool m_held{false};
    };
} // namespace platform
