// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file debris_pool.hpp
 * @brief The engine's debris: breaks the destructible nodes
 *        (runtime/components/destructible_component.hpp) into their pieces
 *        and keeps those pieces within a lifetime and a budget.
 *
 * Built with the engine's physics only (@c ALPHA_WITH_PHYSICS).
 */

#pragma once

#include <cstddef>
#include <memory>
#include <vector>

#include <core/export.hpp>
#include <core/math/dvec3.hpp>
#include <core/math/vec3.hpp>

namespace core
{
    struct event_bus;
} // namespace core

namespace runtime
{
    struct node;

    /**
     * @brief The pieces of every broken destructible node, owned by
     *        @ref runtime::engine as @c engine::debris
     *        (@c engine_services::debris).
     *
     * **Breaking.** It listens to the physics world's contacts on the event
     * bus handed to @ref init: a contact that meets a node with an unbroken
     * @ref destructible_component with at least the component's
     * @c break_impulse (@c physics::collision_event::impulse) asks for that
     * node to break, as @ref request_break does, with the blow's impulse
     * along the contact normal into the node. A break asked for is done at
     * the next @ref update (the engine's @c debris system, in the
     * @c post_physics stage after the step, on game time): the node is
     * disabled and, for each piece of its fracture, a node of its scene is
     * put where that piece of it was, at its world pose, with a
     * @ref mesh_component drawing the piece with the node's material (when
     * the node has one and the scene a GPU device), a convex-hull
     * @ref collider_component of the piece on the node's collider's layer
     * and physics material, and a dynamic @ref rigidbody_component of the
     * piece's mass at the component's density. Each piece moves as the node
     * did, plus its share of the blow (the pieces nearer the point of the
     * blow taking more, the whole carrying the blow's momentum) and
     * the component's burst speed out from that point.
     *
     * **Lifetime and budget.** A piece lasts the component's
     * @c debris_lifetime of game time; at most @ref max_pieces are in play,
     * the oldest going first when a break puts in more. A piece that goes
     * is disabled and kept: a later break of the same fracture puts it in
     * again, with no node or component made, and at most @ref max_pieces
     * are kept so, the oldest destroyed beyond that. A piece whose node its
     * scene destroyed (an unload) is forgotten.
     */
    struct ALPHA_API debris_pool
    {
        /** @brief The pieces in play at most, unless @ref set_max_pieces says otherwise. */
        static constexpr std::size_t default_max_pieces = 256;

        debris_pool();
        ~debris_pool();

        debris_pool(const debris_pool&) = delete;
        debris_pool& operator=(const debris_pool&) = delete;
        debris_pool(debris_pool&&) = delete;
        debris_pool& operator=(debris_pool&&) = delete;

        /**
         * @brief Listens to the contacts on @p events, which must outlive
         *        @ref quit; with a null bus only @ref request_break breaks.
         */
        void init(core::event_bus* events);

        /** @brief Stops listening and forgets every piece and break asked for; the pieces' nodes stay in their scenes.
         */
        void quit();

        /**
         * @brief Asks for @p target, a node with an unbroken
         *        @ref destructible_component that has a fracture, to break
         *        at the next @ref update, as a blow of @p impulse
         *        (newton-seconds, world space) at world point @p point;
         *        marks the component broken. False, and nothing happens,
         *        for any other node.
         */
        bool request_break(node& target, const core::math::dvec3& point, const core::math::vec3& impulse);

        /**
         * @brief Breaks the nodes asked for, then ages every piece by
         *        @p delta_seconds and takes back the ones whose time is up
         *        and the oldest beyond @ref max_pieces.
         */
        void update(float delta_seconds);

        /** @brief The pieces in play at most; at least 1. */
        void set_max_pieces(std::size_t count);
        std::size_t max_pieces() const noexcept;

        /** @brief The pieces in play. */
        std::size_t live_pieces() const noexcept;
        /** @brief The pieces taken back and kept for a later break. */
        std::size_t pooled_pieces() const noexcept;
        /** @brief The breaks done since @ref init. */
        std::size_t breaks() const noexcept;
        /** @brief The nodes of the pieces in play, oldest first. */
        std::vector<node*> pieces() const;

    private:
        struct impl;
        std::unique_ptr<impl> m_impl;
    };
} // namespace runtime
