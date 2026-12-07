// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file networking.hpp
 * @brief The engine's networking: the servers and clients a game opens on
 *        the network transport (core/net/transport.hpp), with the
 *        project's key and simulated conditions, updated every frame, and
 *        their traffic in the profiler and the frame statistics.
 */

#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include <core/export.hpp>
#include <core/net/transport.hpp>
#include <runtime/replication/replication_settings.hpp>

namespace runtime::replication
{
    class replicator;
} // namespace runtime::replication

namespace runtime
{
    struct network_settings;

    /** @brief What every server and client a @ref network_hub updates sent and received, summed over their connections.
     */
    struct network_totals
    {
        /** @brief Servers running and clients open (connecting, connected or ended but not closed). */
        int servers{0};
        int clients{0};
        /** @brief Connections up: each server's connected clients, and each connected client. */
        int connections{0};
        /** @brief Bandwidth sent and received over every connection, in kilobits per second. */
        float sent_kbps{0.0f};
        float received_kbps{0.0f};
        /** @brief The average round trip and packet loss over the connections, in milliseconds and percent. */
        float rtt_ms{0.0f};
        float packet_loss_percent{0.0f};
    };

    /**
     * @brief The servers and clients a game opens, made with the project's
     *        networking settings (@ref network_settings: the shared key, the
     *        timeout and the simulated conditions) and updated once a frame:
     *        the engine's @c network system, in the update stage before the
     *        scripts' updates and also while the game is paused, so what
     *        arrived is there for the frame's scripts and what they send goes
     *        out at the next frame's start.
     *
     * The hub holds its servers and clients weakly: the code that opened
     * one (a script's @c net.host / @c net.join, say) owns it, and it closes
     * when its owner lets go; @ref quit closes those still open. It keeps its
     * own clock, seconds since it was made on the monotonic clock, so the
     * connections run in real time whatever the game's time scale; a test
     * drives @ref update with a time of its own instead.
     *
     * Each update records the totals (@ref totals) as profiler counters
     * (@c net.sent_kbps, @c net.received_kbps, @c net.rtt_ms,
     * @c net.packet_loss_percent, @c net.connections) and keeps them for the
     * frame statistics (@c --stats-out's @c network).
     */
    class ALPHA_API network_hub
    {
    public:
        network_hub();
        ~network_hub();

        network_hub(const network_hub&) = delete;
        network_hub& operator=(const network_hub&) = delete;
        network_hub(network_hub&&) = delete;
        network_hub& operator=(network_hub&&) = delete;

        /**
         * @brief Takes the key, the timeout and the simulated conditions from
         *        @p settings; a key that is not 64 hexadecimal digits is an
         *        error, and the development key is used in its place, as it is
         *        for an empty one (with a warning).
         */
        void init(const network_settings& settings);

        /** @brief Closes every server and client still open: the servers stop, the clients disconnect. */
        void quit();

        /** @brief Seconds on the hub's clock. */
        double now() const noexcept;

        /**
         * @brief Starts a server on @p address and @p port (0 for a free one)
         *        for up to @p max_clients clients, with the hub's key, timeout
         *        and conditions.
         * @return The server, or null, with @p error saying why.
         */
        std::shared_ptr<core::net::server>
        host(std::string_view address, std::uint16_t port, int max_clients, std::string* error = nullptr);

        /**
         * @brief Starts connecting a client, as @p client_id, to the server at
         *        @p address (@c "address:port"), with the hub's key, timeout
         *        and conditions.
         * @return The client, or null, with @p error saying why.
         */
        std::shared_ptr<core::net::client>
        join(std::string_view address, std::uint64_t client_id, std::string* error = nullptr);

        /**
         * @brief Updates @p replicator (runtime/replication/replication.hpp)
         *        at each update from now on, after the servers and clients,
         *        until its owner lets go of it: the hub holds it weakly.
         */
        void replicate(const std::shared_ptr<replication::replicator>& replicator);

        /** @brief Updates every open server and client at @ref now and records the totals; the engine's system. */
        void update();

        /** @brief Updates every open server and client at @p time, which must not go back, and records the totals. */
        void update(double time);

        /** @brief The totals the last update recorded. */
        const network_totals& totals() const noexcept
        {
            return m_totals;
        }

        /** @brief The key the hub's servers and clients share. */
        const core::net::key& key() const noexcept
        {
            return m_key;
        }

        /** @brief The conditions simulated on what each server and client the hub makes sends. */
        const core::net::conditions& conditions() const noexcept
        {
            return m_conditions;
        }

        /** @brief The transport settings the hub's servers and clients are made with (the timeout among them). */
        const core::net::transport_settings& transport() const noexcept
        {
            return m_transport;
        }

        /** @brief How often and how much the replicators a game makes replicate (the project's settings). */
        const replication::replication_settings& replication() const noexcept
        {
            return m_replication;
        }

        /** @brief The key a hub uses without one of the project's: fixed, so any build of the engine shares it. */
        static core::net::key development_key() noexcept;

    private:
        core::net::key m_key;
        core::net::conditions m_conditions;
        core::net::transport_settings m_transport;
        std::vector<std::weak_ptr<core::net::server>> m_servers;
        std::vector<std::weak_ptr<core::net::client>> m_clients;
        std::vector<std::weak_ptr<replication::replicator>> m_replicators;
        network_totals m_totals;
        replication::replication_settings m_replication;
        double m_epoch{0.0};
        double m_last_time{0.0};
    };
} // namespace runtime
