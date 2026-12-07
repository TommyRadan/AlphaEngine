// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file buoyancy_component.hpp
 * @brief Component that floats its node's rigidbody on the water surfaces
 *        of its scene.
 */

#pragma once

#include <vector>

#include <core/export.hpp>
#include <core/math/vec3.hpp>
#include <runtime/physics/buoyancy.hpp>

namespace runtime
{
    struct node;

    /**
     * @brief Floats its node's dynamic @ref rigidbody_component on the water
     *        surfaces (@ref water_component) of the node's scene: the box of
     *        @ref size around @ref center, in the node's own space, stands
     *        for the body, and each fixed step, before the physics step, the
     *        water under it lifts it and drags it (runtime/physics/buoyancy.hpp).
     *
     * The box is placed where the last physics step left the body
     * (@ref rigidbody_component::simulated_pose), which its node's pose
     * trails, at the node's scale; at the node before the body's first step
     * and when game code has moved the node further than the box is across.
     * Over each of its cells the highest surface of an active water that
     * covers the cell's point counts, at the simulation's clock
     * (@ref water_component::clock_of), the time the coming step reaches,
     * with that water's density; the lift is against the physics world's
     * gravity, whatever the body's gravity scale. A box of the body's mass
     * and its collider's size, lying level on still water, comes to rest with
     * as much of it under water as the water of its weight fills: @c mass /
     * (density @c size.x @c size.y) deep.
     *
     * The forces keep the body awake until it has stayed still, moving and
     * turning slower than the physics engine's own test for sleep allows,
     * for @ref settle_steps fixed steps in a row; then they no longer do, so
     * a body come to rest on still water falls asleep and costs the
     * simulation nothing. The physics engine's test alone would let a body
     * bobbing a centimetre or two about its draft fall asleep there. It
     * stays asleep while the share of the box under water stays as it was
     * when it fell asleep, and is woken when the water moves under it.
     * Without a dynamic rigidbody, or without the physics world, the
     * component does nothing.
     */
    struct ALPHA_API buoyancy_component
    {
        /** @brief The box's sides in metres, along the node's axes, before the node's scale. */
        core::math::vec3 size{1.0f, 1.0f, 1.0f};
        /** @brief The box's centre in the node's own space. */
        core::math::vec3 center{0.0f, 0.0f, 0.0f};
        /**
         * @brief How fast the water slows what moves through it, per second:
         *        each cell under water is dragged against its velocity by
         *        this times its eighth of the mass times the share of it
         *        under water, so the speed of a body wholly under water
         *        decays at this rate, to 1/e of itself in 1/@c drag seconds,
         *        and that of one floating half under, at half of it.
         */
        float drag{4.0f};

        /** @brief How many fixed steps in a row a body must stay still before the forces let it fall asleep. */
        static constexpr int settle_steps = 32;
        /** @brief The speed, in metres per second, under which a body's centre of mass is still. */
        static constexpr float settle_speed = 0.005f;
        /** @brief The rate of turn, in radians per second, under which a body is still. */
        static constexpr float settle_spin = 0.01f;

        /** @brief Lifts and drags the node's rigidbody for the next physics step. */
        void on_fixed_update(node& owner);

        /** @brief The share, 0 to 1, of the box under water at the last fixed step. */
        float submerged() const noexcept
        {
            return m_submerged;
        }

    private:
        float m_submerged{0.0f};
        int m_still_steps{0};
        std::vector<physics::buoyancy_force> m_forces;
    };
} // namespace runtime
