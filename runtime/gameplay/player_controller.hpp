// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file player_controller.hpp
 * @brief A player of the game: the pawn it possesses and the input actions
 *        and axes it hands that pawn.
 *
 * The gameplay framework (runtime/gameplay/game_framework.hpp) holds one
 * controller per player, numbered from 0 as @c core::input numbers its
 * players. A controller possesses at most one pawn, a node with a
 * @c pawn_component (runtime/components/pawn_component.hpp), and a pawn has
 * at most one controller. Each fixed step, before any behaviour's
 * @c on_fixed_update, the framework reads the player's axes and actions
 * from @c core::input by the names the controller's @ref input_map gives
 * and writes them into its pawn, which moves itself from them, or leaves
 * that to the game's scripts (see @c pawn_component).
 */

#pragma once

#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <core/export.hpp>
#include <runtime/node_handle.hpp>

namespace runtime
{
    struct node;
} // namespace runtime

namespace runtime::gameplay
{
    class game_framework;

    /**
     * @brief The input a controller hands its pawn: the @c core::input axis
     *        names of its movement and its look, and the action names it
     *        passes on. An empty name passes nothing on.
     *
     * The names are those the game binds with @c core::input::bind_axis and
     * @c bind_action (Lua's @c input.bind_axis / @c input.bind_action); a
     * name nothing is bound to reads as 0, or as not held.
     */
    struct input_map
    {
        /** @brief The axis that moves the pawn right (+) and left (-). */
        std::string move_x{"move_right"};
        /** @brief The axis that moves the pawn forward (+) and back (-). */
        std::string move_y{"move_forward"};
        /** @brief The axis that turns the pawn's look right (+) and left (-). */
        std::string look_x{"look_right"};
        /** @brief The axis that turns the pawn's look up (+) and down (-). */
        std::string look_y{"look_up"};
        /** @brief The actions passed on, as held, pressed and released this fixed step. */
        std::vector<std::string> actions{"jump"};
    };

    /** @brief See the file notes. Made by the @ref game_framework only. */
    class ALPHA_API player_controller
    {
    public:
        player_controller(game_framework& game, int index);
        ~player_controller() = default;
        player_controller(const player_controller&) = delete;
        player_controller& operator=(const player_controller&) = delete;
        player_controller(player_controller&&) = delete;
        player_controller& operator=(player_controller&&) = delete;

        /** @brief The player's number, from 0, as @c core::input numbers it. */
        int index() const noexcept
        {
            return m_index;
        }

        /** @brief The pawn the player possesses, or @c nullptr for none (or one since destroyed). */
        node* pawn() const noexcept
        {
            return m_pawn.get();
        }

        /** @brief Possesses @p pawn; see @c game_framework::possess. */
        bool possess(node& pawn);

        /** @brief Lets go of the pawn; see @c game_framework::unpossess. */
        void unpossess();

        /** @brief Spawns the player; see @c game_framework::spawn. */
        node* spawn(node* spawn_point = nullptr, std::string_view prefab = {});

        /** @brief The names of the input handed to the pawn. */
        const input_map& input() const noexcept
        {
            return m_input;
        }

        /** @brief Changes the names of the input handed to the pawn, from the next fixed step. */
        void set_input(input_map map)
        {
            m_input = std::move(map);
        }

    private:
        friend class game_framework;

        game_framework* m_game;
        int m_index;
        node_handle m_pawn;
        input_map m_input;
    };
} // namespace runtime::gameplay
