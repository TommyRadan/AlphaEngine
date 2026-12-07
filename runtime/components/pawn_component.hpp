// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file pawn_component.hpp
 * @brief Marks a node as a pawn, a character a player can possess, and
 *        holds the input its controller hands it.
 *
 * A player controller (runtime/gameplay/player_controller.hpp) possesses a
 * pawn and writes its player's movement, look and actions into it each fixed
 * step; a script, or an AI, may write them into a pawn no player possesses
 * the same way (@ref pawn_component::set_move, ...). With a
 * @ref pawn_component::move_speed the pawn walks itself from that input,
 * after the behaviours' fixed steps: through its node's
 * @c character_controller_component when it has one (jumping on its jump
 * action with a @ref pawn_component::jump_speed), else by moving its node;
 * with none it leaves moving to the game's scripts. Which player possesses
 * a pawn is the gameplay framework's to say
 * (@c game_framework::controller_of), never the pawn's.
 */

#pragma once

#include <string>
#include <string_view>
#include <vector>

#include <core/export.hpp>
#include <core/math/vec2.hpp>
#include <runtime/component.hpp>

namespace runtime
{
    struct node;

    /** @brief See the file notes. */
    struct ALPHA_API pawn_component
    {
        /** @brief After the behaviours' fixed steps, so a script's input this step moves the pawn this step. */
        static constexpr int update_order = component_order::behaviors + 100;

        /**
         * @brief The player (from 0) the pawn is possessed by as the game
         *        starts, when that player possesses nothing yet; -1 for none.
         */
        int auto_possess{-1};
        /** @brief How fast the pawn walks at full input, in m/s; 0 leaves moving it to the game's scripts. */
        float move_speed{0.0f};
        /** @brief How fast the pawn jumps (m/s, up) on its jump action, with a character controller; 0 for never. */
        float jump_speed{0.0f};
        /** @brief How fast the pawn turns to face the way it walks, in degrees per second; 0 for never. */
        float turn_rate{0.0f};
        /**
         * @brief Whether the pawn walks relative to the gameplay camera's view
         *        (forward away from the camera, along the ground), or else
         *        along the world's axes (forward +X, right -Y).
         */
        bool view_relative{true};
        /** @brief The action that makes the pawn jump. */
        std::string jump_action{"jump"};

        /** @brief The movement input: x right (+) and left (-), y forward (+) and back (-), each in [-1, 1]. */
        core::math::vec2 move() const noexcept
        {
            return m_move;
        }

        /** @brief Sets the movement input (see @ref move). */
        void set_move(const core::math::vec2& value) noexcept
        {
            m_move = value;
        }

        /** @brief The look input: x right (+) and left (-), y up (+) and down (-). */
        core::math::vec2 look() const noexcept
        {
            return m_look;
        }

        /** @brief Sets the look input (see @ref look). */
        void set_look(const core::math::vec2& value) noexcept
        {
            m_look = value;
        }

        /** @brief Whether the action @p name is held. */
        bool action_down(std::string_view name) const noexcept;

        /** @brief Whether the action @p name was pressed during the latest fixed step. */
        bool action_pressed(std::string_view name) const noexcept;

        /** @brief Whether the action @p name was released during the latest fixed step. */
        bool action_released(std::string_view name) const noexcept;

        /** @brief Sets the state of the action @p name: held, and pressed or released this fixed step. */
        void set_action(std::string_view name, bool down, bool pressed = false, bool released = false);

        /** @brief Zeroes the movement and the look and lets go of every action. */
        void clear_input() noexcept;

        /** @brief Starts with no input: a copy of a pawn carries none of its source's. */
        void on_attach(node& owner);

        /** @brief Walks the pawn from its input (see the file notes). */
        void on_fixed_update(node& owner);

    private:
        struct action_state
        {
            std::string name;
            bool down{false};
            bool pressed{false};
            bool released{false};
        };

        const action_state* find_action(std::string_view name) const noexcept;

        core::math::vec2 m_move{};
        core::math::vec2 m_look{};
        std::vector<action_state> m_actions;
    };
} // namespace runtime
