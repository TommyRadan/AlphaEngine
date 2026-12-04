// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file character_controller_component.hpp
 * @brief Component that walks a node through the physics world as a
 *        character.
 */

#pragma once

#include <cstdint>
#include <memory>

#include <core/export.hpp>
#include <core/math/vec3.hpp>
#include <runtime/physics/physics_body.hpp>

namespace runtime
{
    struct node;

    /**
     * @brief Moves a node as a character: a capsule that walks, falls,
     *        jumps, climbs steps and slopes and rides moving platforms,
     *        moved by the physics world's character controller rather than
     *        by the rigid-body solver (see @ref physics::world).
     *
     * The capsule stands on the engine's up axis (+Z) with its lowest point
     * at the node's origin, of the radius and height its settings give
     * (@ref physics::character_settings). The game drives it by asking for a
     * velocity to walk at (@ref move, kept until changed; its vertical part
     * is ignored), for a jump (@ref jump) or for a velocity outright
     * (@ref set_velocity); every physics step the character walks at that
     * velocity along the ground it stands on, adds the velocity of that
     * ground (a moving or turning platform carries it), falls under the
     * world gravity times its gravity scale when nothing holds it up, walks
     * up steps as high as @ref physics::character_settings::step_height,
     * keeps to the ground going down slopes and steps, and cannot walk up
     * slopes steeper than @ref physics::character_settings::max_slope_angle.
     * It pushes the dynamic bodies it walks into with up to
     * @ref physics::character_settings::push_strength and is pushed by the
     * moving bodies that walk into it.
     *
     * The node follows the character: every rendered frame its world
     * position is overwritten with the character's, blended between the
     * last two fixed steps; its rotation is the game's, so turning the node
     * to face where it walks is up to the game. Moving the node from game
     * code teleports the character there at the next step.
     *
     * After each step the component reports the character's velocity and
     * the ground it stands on (@ref ground_state, @ref is_grounded,
     * @ref ground_normal, @ref ground_velocity, @ref ground_node).
     *
     * The character is created at the start of the next physics step, leaves
     * the simulation at once when the node is disabled and comes back at once
     * where the node then is when it is enabled; changing its radius or height reshapes it in place, at the
     * first step where the new capsule fits. The settings and
     * state live on the heap (a stable address the physics world keeps while
     * the component is relocated in its pool). A node with a character
     * controller should carry no rigidbody or collider: the character is its
     * presence in the physics world.
     */
    struct ALPHA_API character_controller_component
    {
        /** @brief A character of the default settings. */
        character_controller_component();
        explicit character_controller_component(const physics::character_settings& settings);
        /** @brief Unregisters from the physics world if still registered. */
        ~character_controller_component();

        character_controller_component(const character_controller_component&) = delete;
        character_controller_component& operator=(const character_controller_component&) = delete;
        character_controller_component(character_controller_component&& other) noexcept = default;
        character_controller_component& operator=(character_controller_component&& other) noexcept;

        /** @brief Registers the character with the physics world. */
        void on_attach(node& owner);
        /** @brief Unregisters it; the character leaves the simulation. */
        void on_destroy();
        /** @brief Takes the character out of (or back into) the simulation with its node. */
        void on_active_changed(node& owner, bool active);

        physics::character_settings settings() const;
        /** @brief Replaces the settings; applied at the next step. */
        void set_settings(const physics::character_settings& settings);

        float radius() const;
        /**
         * @brief Reshapes the character, keeping where it is and how it
         *        moves, at the first step where the new capsule fits; until
         *        then (grown under a low ceiling, say) it keeps its old one.
         */
        void set_radius(float radius);
        float height() const;
        /** @brief Reshapes the character as @ref set_radius does. */
        void set_height(float height);
        /** @brief The steepest walkable slope, in degrees from level. */
        float max_slope_angle() const;
        void set_max_slope_angle(float degrees);
        float step_height() const;
        void set_step_height(float height);
        float stick_to_floor() const;
        void set_stick_to_floor(float distance);
        float mass() const;
        void set_mass(float mass);
        float push_strength() const;
        void set_push_strength(float newtons);
        float gravity_scale() const;
        void set_gravity_scale(float scale);
        std::uint32_t layer() const;
        void set_layer(std::uint32_t layer);

        /**
         * @brief Walks at @p velocity (m/s) from the next step on, until
         *        changed; its part along the up axis is ignored. A zero
         *        velocity stands still.
         */
        void move(const core::math::vec3& velocity);
        /** @brief The velocity last given to @ref move. */
        core::math::vec3 move_velocity() const;

        /**
         * @brief Jumps at @p speed (m/s, up) at the next step, when the
         *        character then stands on walkable ground; dropped otherwise.
         */
        void jump(float speed);

        /**
         * @brief Gives the character @p velocity (m/s) outright at the next
         *        step, in place of walking and of the ground's velocity (a
         *        knockback, a launch pad); gravity acts on from there.
         */
        void set_velocity(const core::math::vec3& velocity);

        /**
         * @brief The velocity in m/s the character moved at over the last
         *        step (how far it moved over the step's length): zero
         *        standing still or held against a wall, the platform's while
         *        it rides one.
         */
        core::math::vec3 velocity() const;

        /** @brief Where the character stood at the end of the last step. */
        physics::ground_state ground_state() const;
        /** @brief True when the character stands on walkable ground. */
        bool is_grounded() const;
        /** @brief The normal of the ground it touches; zero in the air. */
        core::math::vec3 ground_normal() const;
        /** @brief The velocity of the ground it touches (a moving platform's); zero in the air. */
        core::math::vec3 ground_velocity() const;
        /** @brief The node of the body it touches, or @c nullptr in the air or on a node since destroyed. */
        node* ground_node() const;

    private:
        // The heap state; recreated if this component was moved from.
        physics::character_state& state();
        const physics::character_state& state() const;
        void release();

        std::unique_ptr<physics::character_state> m_state;
    };
} // namespace runtime
