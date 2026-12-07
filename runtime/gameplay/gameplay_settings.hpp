// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file gameplay_settings.hpp
 * @brief The @c gameplay settings section: the game mode a project runs
 *        when its scenes name none, the pawn its players spawn as and how
 *        many players it has (runtime/gameplay/game_framework.hpp).
 *
 * In @c settings.json, or a project's @c settings:
 * @code
 * "gameplay": {
 *     "game_mode": "scripts/rules.lua",
 *     "pawn_prefab": "prefabs/character.prefab.json",
 *     "players": 1
 * }
 * @endcode
 */

#pragma once

#include <string>

#include <core/export.hpp>

namespace core
{
    class settings_registry;
}

namespace runtime::gameplay
{
    /** @brief The @c gameplay section (see the file notes). */
    struct gameplay_settings
    {
        /**
         * @brief @c gameplay.game_mode: the mode run while no loaded scene
         *        carries a @c game_mode_component, a registered behaviour
         *        type's name or the VFS path of a Lua script (ending in
         *        @c .lua); empty for the default rules.
         */
        std::string game_mode;
        /**
         * @brief @c gameplay.pawn_prefab: the prefab a player spawns as when
         *        the running mode's node names none, a GUID or a VFS path;
         *        empty for none.
         */
        std::string pawn_prefab;
        /** @brief @c gameplay.players: how many players the game starts with when its mode does not say. */
        unsigned int players{1};
    };

    /** @brief The most players a game has. */
    inline constexpr unsigned int max_players = 16;

    /** @brief Registers the @c gameplay section against @p registry, read into @p out. */
    ALPHA_API void register_settings(core::settings_registry& registry, gameplay_settings& out);
} // namespace runtime::gameplay
