// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file game_mode_component.hpp
 * @brief Marks a node as the one a game mode runs on: its rules are the
 *        node's first behaviour that is a @c gameplay::game_mode, else its
 *        first scripted behaviour (runtime/gameplay/game_framework.hpp).
 */

#pragma once

#include <string>

namespace runtime
{
    /**
     * @brief The game mode a scene runs, and what its players start with.
     *        Of the loaded scenes, the latest one with an active mode node
     *        runs its mode.
     */
    struct game_mode_component
    {
        /**
         * @brief The prefab a player spawns as, a GUID or a VFS path; empty
         *        for the project's @c gameplay.pawn_prefab.
         */
        std::string pawn_prefab;
        /** @brief How many players the mode starts with; 0 for the project's @c gameplay.players. */
        int players{0};
    };
} // namespace runtime
