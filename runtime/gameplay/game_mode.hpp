// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file game_mode.hpp
 * @brief The rules of a game, as the gameplay framework asks them
 *        (@ref game_rules), the behaviour that carries them on a node of a
 *        scene (@ref game_mode), and the state a game keeps while its mode
 *        runs (@ref game_state).
 *
 * A game's rules decide how its players start, where they spawn, what they
 * spawn as and what they may possess. The gameplay framework
 * (runtime/gameplay/game_framework.hpp) asks them through the hooks of
 * @ref game_rules, each of which has a default, so a mode overrides only
 * what it changes. A native mode derives from @ref game_mode, a behaviour,
 * and is registered with the type registry like any behaviour
 * (@c registry.register_behavior<my_mode>("my_mode")); a scripted mode is a
 * Lua behaviour whose script defines hooks of the same names
 * (runtime/scripting/lua_behavior.hpp). Either runs on a node that carries
 * a @c game_mode_component (runtime/components/game_mode_component.hpp),
 * in a scene or, named by the project's @c gameplay.game_mode setting, in
 * the persistent scene; see @ref game_framework for which one runs.
 *
 * The hooks run on the main thread, outside any scene walk (the framework
 * calls them from its own systems and from the calls game code makes), so
 * a hook may create, destroy and possess nodes at once.
 */

#pragma once

#include <span>
#include <string>
#include <string_view>

#include <core/export.hpp>
#include <runtime/ai/blackboard.hpp>
#include <runtime/behavior.hpp>

namespace runtime
{
    struct node;
} // namespace runtime

namespace runtime::gameplay
{
    class game_framework;
    class player_controller;

    /**
     * @brief What the running game keeps beside its scenes: its phase, how
     *        long it has run and any values its rules and scripts share.
     *
     * Started afresh each time a mode starts, before its
     * @ref game_rules::on_game_start.
     */
    struct game_state
    {
        /** @brief The game's phase, as its rules name it (@c "warmup", @c "playing", ...); empty at the start. */
        std::string phase;
        /** @brief Seconds of game time since the mode started. */
        double elapsed{0.0};
        /** @brief Values by key, as a behaviour tree's blackboard holds them (runtime/ai/blackboard.hpp). */
        ai::blackboard values;
    };

    /**
     * @brief The hooks the gameplay framework asks a game's rules; every one
     *        has a default (see each).
     */
    class ALPHA_API game_rules
    {
    public:
        game_rules() = default;
        virtual ~game_rules() = default;
        game_rules(const game_rules&) = default;
        game_rules& operator=(const game_rules&) = default;
        game_rules(game_rules&&) = default;
        game_rules& operator=(game_rules&&) = default;

        /**
         * @brief The mode starts: the scenes it runs over are loaded and its
         *        players exist, none of them possessing anything. By default
         *        @c game.start_players().
         */
        virtual void on_game_start(game_framework& game);

        /** @brief The mode ends: another mode takes over, or the engine quits. By default nothing. */
        virtual void on_game_end(game_framework& game);

        /**
         * @brief Where @p player spawns, among @p candidates: the enabled
         *        spawn points that admit the player (a point's @c player is
         *        the player's index or -1), in the scenes' walk order, never
         *        empty. @c nullptr spawns the player nowhere.
         *
         * By default a point reserved for the player wins over one any
         * player may use, and among those the one used least recently (one
         * never used first, in walk order).
         */
        virtual node*
        choose_spawn_point(game_framework& game, player_controller& player, std::span<node* const> candidates);

        /**
         * @brief Makes the pawn @p player spawns as at @p spawn_point, whose
         *        world pose the framework gives it afterwards: @p prefab is
         *        the prefab the spawn asked for, else the mode's pawn prefab
         *        (empty for none). @c nullptr spawns nothing.
         *
         * By default the prefab instantiated under the root of the spawn
         * point's scene, or with no prefab an empty node named @c pawn
         * there. A pawn without a @c pawn_component is given one.
         */
        virtual node*
        make_pawn(game_framework& game, player_controller& player, node& spawn_point, std::string_view prefab);

        /** @brief Whether @p player may possess @p pawn; by default true. */
        virtual bool can_possess(game_framework& game, player_controller& player, node& pawn);

        /** @brief @p player has just possessed @p pawn. By default nothing. */
        virtual void on_possessed(game_framework& game, player_controller& player, node& pawn);

        /** @brief @p player has just let go of @p pawn, which still exists. By default nothing. */
        virtual void on_unpossessed(game_framework& game, player_controller& player, node& pawn);

        /** @brief @p player has spawned as @p pawn, which it possesses. By default nothing. */
        virtual void on_player_spawned(game_framework& game, player_controller& player, node& pawn);
    };

    /**
     * @brief A game's rules as a behaviour: derive from it, override the
     *        hooks the game changes, register it with the type registry and
     *        attach it to the node that carries the @c game_mode_component.
     *
     * The behaviour's own lifecycle hooks (@c on_start, @c on_update, ...)
     * run as any behaviour's do; @ref on_game_start runs when the framework
     * starts the mode, which, for a mode in the scene the game starts with,
     * is before the behaviour's @c on_start.
     */
    class ALPHA_API game_mode : public behavior, public game_rules
    {
    };
} // namespace runtime::gameplay
