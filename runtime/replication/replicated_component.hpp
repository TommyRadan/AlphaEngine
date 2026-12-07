// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file replicated_component.hpp
 * @brief Marks a node for replication: what of it a server sends its
 *        clients, who owns it, and how much it matters to each client.
 */

#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include <core/export.hpp>

namespace runtime
{
    /** @brief Who decides a replicated node's properties. */
    enum class replication_authority : std::uint8_t
    {
        /** @brief The server: it sends the properties to every client, which applies them. */
        server,
        /**
         * @brief The client that owns the node (@ref replicated_component::owner):
         *        it sends the properties to the server, which applies them and
         *        sends them on to the other clients.
         */
        owner,
        /**
         * @brief The server, from the inputs of the client that owns the node:
         *        that client predicts the node by running each input through
         *        the simulation at once and sends the inputs to the server,
         *        which runs them through the same simulation and sends back the
         *        state with the last input it ran; the client puts the node in
         *        that state and runs the inputs the server has not yet run
         *        again (reconciliation). See runtime/replication/replication.hpp.
         */
        predicted,
    };

    /**
     * @brief Marks its node for replication (runtime/replication/replication.hpp):
     *        a server's replicator sends the node's replicated properties to
     *        each client it is relevant to, and a client's replicator makes it
     *        there (from its prefab, or as the node of the same path in the
     *        same scene) and applies them.
     *
     * Registered as @c "replicated" (with the engine's networking):
     * @c properties, @c authority (@c "server", @c "owner" or
     * @c "predicted"), @c owner, @c priority, @c relevancy, @c interpolate
     * and @c hit_radius. Its network id is not
     * saved: the server gives one to each node it replicates.
     */
    struct ALPHA_API replicated_component
    {
        /**
         * @brief The properties replicated, separated by commas or spaces:
         *        @c position, @c rotation and @c scale (the node's local
         *        transform), @c active (its own active flag), and
         *        @c <type>.<field> for a field of the node's component or
         *        behaviour of that registered type (@c rigidbody.linear_velocity,
         *        say), a behaviour's instance fields among them, with
         *        @c script.<property> for a property of the node's first Lua
         *        script. Both sides must name the same properties in the same
         *        order. Empty, it is @c "position, rotation".
         */
        std::string properties;

        /** @brief Who decides the properties. */
        replication_authority authority{replication_authority::server};

        /**
         * @brief The id of the client that owns the node (the id it connected
         *        with), or 0 for the server. A node with owner authority takes
         *        its properties from its owner; a node a client owns is always
         *        relevant to it, and its position decides what else is (see
         *        @ref relevancy).
         */
        std::uint64_t owner{0};

        /**
         * @brief How much the node matters: a snapshot short of room sends the
         *        nodes waiting longest times their priority first, so a
         *        priority of 2 is sent about twice as often as one of 1.
         */
        float priority{1.0f};

        /**
         * @brief The distance, in metres, from a node the client owns within
         *        which the node is relevant to that client; 0, always relevant.
         *        An irrelevant node is removed from the client (made inactive,
         *        for a node of its scene) until it is relevant again.
         */
        float relevancy{0.0f};

        /**
         * @brief Whether a client shows the node's position and rotation
         *        interpolated between the snapshots that carried them, a
         *        little in the past (@c client_replicator::view_time); else as
         *        each snapshot arrives.
         */
        bool interpolate{true};

        /**
         * @brief The radius, in metres, of the sphere around the node's
         *        position a server's lag-compensated hit tests
         *        (@c server_replicator::raycast_at) test it as; 0, never hit.
         *        A server keeps a second of the positions of the nodes with one.
         */
        float hit_radius{0.0f};

        /** @brief The id the server gave the node, the same on every side; 0 until it has one. Not saved. */
        std::uint32_t network_id{0};

        /** @brief @ref properties split into names, @c position and @c rotation when it names none. */
        std::vector<std::string> property_names() const;
    };

    /** @brief The name of @p value (@c "server", @c "owner" or @c "predicted"). */
    ALPHA_API std::string_view replication_authority_name(replication_authority value) noexcept;
} // namespace runtime
