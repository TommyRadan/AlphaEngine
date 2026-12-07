// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file script_game_rules.hpp
 * @brief A game mode written in Lua: the rules of a mode node whose rules
 *        are a script (runtime/gameplay/game_framework.hpp).
 *
 * The rules call the hooks of the node's first scripted behaviour, found
 * again on every call, with that behaviour's @c self first (so a script
 * defines them as @c function mode:on_possessed(player, pawn)):
 * @c on_game_start(), @c on_game_end(),
 * @c choose_spawn_point(player, candidates) (a node, or @c nil for the
 * default choice), @c make_pawn(player, spawn_point, prefab) (a node, or
 * @c nil for the default pawn; @p prefab is @c nil for none),
 * @c can_possess(player, pawn) (a boolean, @c nil for yes),
 * @c on_possessed(player, pawn), @c on_unpossessed(player, pawn) and
 * @c on_player_spawned(player, pawn), each player a @c gameplay player
 * handle and each node a node handle. A hook the script does not define,
 * and one of a behaviour that is not loaded or has failed, runs the default
 * rules' (@c game_rules); a script that defines @c on_game_start starts
 * its players itself (@c gameplay.start_players()). An error in a hook
 * stops the behaviour, as an error in any of its hooks does, and the
 * default rules stand in from then on.
 */

#pragma once

#include <memory>

namespace runtime
{
    struct engine_services;
    struct node;
} // namespace runtime

namespace runtime::gameplay
{
    class game_rules;
} // namespace runtime::gameplay

namespace runtime::scripting
{
    /** @brief The rules of the mode node @p mode_node, over @p services' Lua state (see the file notes). */
    std::unique_ptr<gameplay::game_rules> make_script_rules(const engine_services& services, node& mode_node);
} // namespace runtime::scripting
