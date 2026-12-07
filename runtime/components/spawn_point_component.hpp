// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file spawn_point_component.hpp
 * @brief Marks a node as a place players spawn at: its world position and
 *        rotation are the pawn's as it spawns (runtime/gameplay/game_framework.hpp).
 */

#pragma once

#include <cstdint>
#include <string>

namespace runtime
{
    /**
     * @brief A place players spawn at. The game mode's rules choose among
     *        the enabled points on active nodes that admit a player
     *        (@c game_rules::choose_spawn_point).
     */
    struct spawn_point_component
    {
        /** @brief The player (from 0) the point is reserved for; -1 admits every player. */
        int player{-1};
        /** @brief A name that groups points, so a game spawns at one group of them (@c spawn_points). */
        std::string tag;
        /** @brief Whether players spawn here. */
        bool enabled{true};

        /** @brief When a player last spawned here, counted in spawns; 0 for never. Not saved. */
        std::uint64_t last_used{0};
    };
} // namespace runtime
