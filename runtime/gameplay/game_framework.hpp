// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file game_framework.hpp
 * @brief The gameplay framework: the game mode that runs, the game's state,
 *        its players and the pawns they possess, its spawn points and the
 *        camera it is seen through.
 *
 * The engine owns one framework (@c engine::gameplay, reached as
 * @c engine_services::gameplay, and from Lua as the @c gameplay table) and
 * runs it each frame (runtime/scheduler.hpp's @c engine_order):
 *
 * - In the @c input stage, after the frame's events, @ref update chooses the
 *   game mode. Of the loaded scenes but the tools', the latest one with an
 *   active node carrying a @c game_mode_component runs that node's mode;
 *   with none, the project's @c gameplay.game_mode (runtime/gameplay/gameplay_settings.hpp)
 *   runs on a node the framework makes for it in the persistent scene the
 *   first time; with neither, the default rules run (@ref game_rules). A
 *   mode node's rules are its first behaviour that is a @ref game_mode,
 *   else its first scripted behaviour, whose hooks of the same names stand
 *   in for the rules' (the default for any it lacks). When the choice
 *   changes (a level with its own mode loads, or unloads) the running mode
 *   ends (@ref game_rules::on_game_end), the players let go of their pawns,
 *   the state starts afresh, the players number what the new mode asks for
 *   and the new mode starts (@ref game_rules::on_game_start). The state's
 *   game time advances here too.
 * - In each fixed step, after @c core::input latches the step's edges and
 *   before any behaviour's @c on_fixed_update, @ref feed_input hands each
 *   player's input to its pawn (runtime/gameplay/player_controller.hpp).
 * - In the @c transform_propagation stage, once the world matrices have
 *   settled, @ref update_camera places the gameplay camera
 *   (runtime/gameplay/camera_manager.hpp).
 *
 * Game logic runs on game time: none of it runs while the game is paused.
 * The framework holds nodes by their handles, never their behaviours, so a
 * node destroyed or a game module library reloaded under it is found again
 * or let go of. Main-thread-only, as the scenes are.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include <core/export.hpp>
#include <runtime/gameplay/camera_manager.hpp>
#include <runtime/gameplay/game_mode.hpp>
#include <runtime/gameplay/gameplay_settings.hpp>
#include <runtime/gameplay/player_controller.hpp>
#include <runtime/node_handle.hpp>

namespace runtime
{
    struct engine_services;
    struct node;
} // namespace runtime

namespace runtime::gameplay
{
    /** @brief See the file notes. */
    class ALPHA_API game_framework
    {
    public:
        /**
         * @brief Makes the rules of a mode node whose rules are a script: the
         *        engine's scripting, which reads the node's first scripted
         *        behaviour on every call.
         */
        using script_rules_factory = std::function<std::unique_ptr<game_rules>(node& mode_node)>;

        game_framework();
        ~game_framework();
        game_framework(const game_framework&) = delete;
        game_framework& operator=(const game_framework&) = delete;
        game_framework(game_framework&&) = delete;
        game_framework& operator=(game_framework&&) = delete;

        /**
         * @brief Runs over @p services' scenes, input and clock with
         *        @p settings. No mode runs until the first @ref update.
         */
        void init(const engine_services& services, const gameplay_settings& settings);

        /**
         * @brief Ends the running mode, lets go of every player and of the
         *        gameplay camera (destroying its node). Before the scenes go.
         */
        void quit();

        /** @brief Sets what makes a scripted mode's rules (see @ref script_rules_factory). */
        void set_script_rules(script_rules_factory factory);

        /** @name The running mode */
        /** @{ */

        /** @brief Whether a mode has started (after the first @ref update). */
        bool started() const noexcept
        {
            return m_started;
        }

        /** @brief The node the running mode runs on, or @c nullptr for the default rules. */
        node* mode_node() const noexcept
        {
            return m_mode_node.get();
        }

        /** @brief The running mode's rules: its node's (see the file notes), else the default rules. */
        game_rules& rules();

        /** @brief The running game's state. */
        game_state& state() noexcept
        {
            return m_state;
        }

        /** @copydoc state() */
        const game_state& state() const noexcept
        {
            return m_state;
        }

        /**
         * @brief The prefab players spawn as: the mode node's
         *        @c game_mode_component::pawn_prefab, else the project's
         *        @c gameplay.pawn_prefab; empty for none.
         */
        std::string pawn_prefab() const;

        /** @} */

        /** @name Players */
        /** @{ */

        /** @brief How many players the game has. */
        std::size_t player_count() const noexcept
        {
            return m_players.size();
        }

        /** @brief The player numbered @p index (from 0), or @c nullptr when there is none. */
        player_controller* player(int index) noexcept;

        /** @brief Adds a player, numbered after the others; at most @ref max_players. */
        player_controller* add_player();

        /** @brief The player that possesses @p pawn, or @c nullptr for none. */
        player_controller* controller_of(const node& pawn) noexcept;

        /**
         * @brief Makes @p player possess @p pawn, a node with a
         *        @c pawn_component; false, with a warning, for a node
         *        without one, and false when the rules refuse it
         *        (@ref game_rules::can_possess).
         *
         * The player that possessed @p pawn lets go of it, and @p player of
         * the pawn it possessed, each with @ref game_rules::on_unpossessed;
         * then @ref game_rules::on_possessed. Possessing the pawn the player
         * has does nothing and is true.
         */
        bool possess(player_controller& player, node& pawn);

        /**
         * @brief Makes @p player let go of its pawn, whose input is cleared,
         *        with @ref game_rules::on_unpossessed; nothing without one.
         */
        void unpossess(player_controller& player);

        /**
         * @brief Gives each player that possesses nothing the pawn whose
         *        @c pawn_component::auto_possess is its number (the first in
         *        the scenes' walk order), then spawns each player that still
         *        possesses nothing when there is a pawn prefab
         *        (@ref pawn_prefab). The default rules' @ref game_rules::on_game_start.
         */
        void start_players();

        /** @} */

        /** @name Spawning */
        /** @{ */

        /**
         * @brief The enabled spawn points on active nodes of every loaded
         *        scene but the tools', in the scenes' walk order (the
         *        persistent scene first, then load order); with @p tag, only
         *        those of that tag.
         */
        std::vector<node*> spawn_points(std::string_view tag = {});

        /**
         * @brief Spawns @p player at @p spawn_point, or, with none, at the
         *        spawn point its rules choose among those that admit it
         *        (@ref game_rules::choose_spawn_point): the rules make the
         *        pawn (@ref game_rules::make_pawn) from @p prefab, else the
         *        mode's (@ref pawn_prefab), it takes the point's world
         *        position and rotation, the player possesses it and
         *        @ref game_rules::on_player_spawned follows.
         *
         * Returns the pawn, or @c nullptr, with a warning, when no spawn
         * point admits the player, or when the rules spawn nothing. Callable
         * from a behaviour's hook, as @c scene::create_node is.
         */
        node* spawn(player_controller& player, node* spawn_point = nullptr, std::string_view prefab = {});

        /** @} */

        /** @brief The camera the game is seen through. */
        camera_manager& cameras() noexcept
        {
            return m_cameras;
        }

        /** @copydoc cameras() */
        const camera_manager& cameras() const noexcept
        {
            return m_cameras;
        }

        /** @name Each frame (the engine's systems; see the file notes) */
        /** @{ */

        /** @brief Chooses and starts the mode, and advances the game time by @p seconds. */
        void update(double seconds);

        /** @brief Hands each player's input to its pawn. */
        void feed_input();

        /** @brief Advances the camera's blend by @p seconds of game time and places the gameplay camera. */
        void update_camera(double seconds);

        /** @} */

    private:
        node* find_mode_node();
        node* make_project_mode();
        void start_mode(node* mode);
        void release(player_controller& player, bool notify);
        unsigned int wanted_players();

        const engine_services* m_services{nullptr};
        gameplay_settings m_settings;
        script_rules_factory m_script_factory;

        bool m_started{false};
        bool m_project_mode_tried{false};
        node_handle m_mode_node;
        std::unique_ptr<game_rules> m_script_rules;
        game_rules m_default_rules;
        game_state m_state;

        std::vector<std::unique_ptr<player_controller>> m_players;
        std::uint64_t m_spawns{0};
        camera_manager m_cameras;
    };
} // namespace runtime::gameplay
