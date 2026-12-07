// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#define LOG_CATEGORY "net"

#include <runtime/networking.hpp>

#include <algorithm>
#include <chrono>
#include <utility>

#include <core/log.hpp>
#include <core/profiler.hpp>
#include <runtime/engine_settings.hpp>
#include <runtime/replication/replication.hpp>

namespace runtime
{
    namespace
    {
        double steady_seconds() noexcept
        {
            const auto since = std::chrono::steady_clock::now().time_since_epoch();
            return std::chrono::duration<double>(since).count();
        }

        // Drops the entries whose owner let go.
        template<typename T>
        void prune(std::vector<std::weak_ptr<T>>& entries)
        {
            std::erase_if(entries, [](const std::weak_ptr<T>& entry) { return entry.expired(); });
        }
    } // namespace

    network_hub::network_hub() : m_key{development_key()}, m_epoch{steady_seconds()} {}

    network_hub::~network_hub()
    {
        quit();
    }

    core::net::key network_hub::development_key() noexcept
    {
        // Its 32 bytes spell "AlphaEngine development key, any".
        static constexpr char k_text[] = "AlphaEngine development key, any";
        core::net::key key{};
        for (std::size_t index = 0; index < key.size(); ++index)
        {
            key[index] = static_cast<std::uint8_t>(k_text[index]);
        }
        return key;
    }

    void network_hub::init(const network_settings& settings)
    {
        m_key = development_key();
        if (settings.key.empty())
        {
            LOG_WRN("networking.key is not set: servers and clients use the development key, which any build of the "
                    "engine shares");
        }
        else if (const std::optional<core::net::key> parsed = core::net::key_from_hex(settings.key))
        {
            m_key = *parsed;
        }
        else
        {
            LOG_ERR("networking.key is not 64 hexadecimal digits: servers and clients use the development key");
        }
        m_transport.timeout_seconds = static_cast<int>(settings.timeout_seconds);
        m_replication.rate_hz = settings.replication_rate_hz;
        m_replication.bytes_per_second = static_cast<int>(settings.replication_bytes_per_second);
        m_conditions = core::net::conditions{settings.simulate_latency_ms,
                                             settings.simulate_jitter_ms,
                                             settings.simulate_loss_percent,
                                             settings.simulate_duplicate_percent};
        if (m_conditions.any())
        {
            LOG_INF("simulating the network: %.0f ms latency, %.0f ms jitter, %.1f%% loss, %.1f%% duplicates",
                    static_cast<double>(m_conditions.latency_ms),
                    static_cast<double>(m_conditions.jitter_ms),
                    static_cast<double>(m_conditions.loss_percent),
                    static_cast<double>(m_conditions.duplicate_percent));
        }
    }

    void network_hub::quit()
    {
        for (const std::weak_ptr<core::net::server>& entry : m_servers)
        {
            if (const std::shared_ptr<core::net::server> server = entry.lock())
            {
                server->stop();
            }
        }
        for (const std::weak_ptr<core::net::client>& entry : m_clients)
        {
            if (const std::shared_ptr<core::net::client> client = entry.lock())
            {
                client->disconnect();
            }
        }
        m_servers.clear();
        m_clients.clear();
        m_replicators.clear();
        m_totals = {};
    }

    double network_hub::now() const noexcept
    {
        return steady_seconds() - m_epoch;
    }

    std::shared_ptr<core::net::server>
    network_hub::host(std::string_view address, std::uint16_t port, int max_clients, std::string* error)
    {
        core::net::transport_settings settings = m_transport;
        settings.max_clients = max_clients;
        auto made = std::make_shared<core::net::server>(settings);
        if (!made->start(address, port, m_key, std::max(now(), m_last_time), error))
        {
            return nullptr;
        }
        made->set_conditions(m_conditions);
        prune(m_servers);
        m_servers.push_back(made);
        return made;
    }

    std::shared_ptr<core::net::client>
    network_hub::join(std::string_view address, std::uint64_t client_id, std::string* error)
    {
        auto made = std::make_shared<core::net::client>(m_transport);
        if (!made->connect(address, m_key, client_id, std::max(now(), m_last_time), error))
        {
            return nullptr;
        }
        made->set_conditions(m_conditions);
        prune(m_clients);
        m_clients.push_back(made);
        return made;
    }

    void network_hub::update()
    {
        update(now());
    }

    void network_hub::replicate(const std::shared_ptr<replication::replicator>& replicator)
    {
        if (replicator == nullptr)
        {
            return;
        }
        prune(m_replicators);
        m_replicators.push_back(replicator);
    }

    void network_hub::update(double time)
    {
        m_last_time = std::max(time, m_last_time);
        prune(m_servers);
        prune(m_clients);
        network_totals totals;
        float rtt_sum = 0.0f;
        float loss_sum = 0.0f;
        const auto add = [&totals, &rtt_sum, &loss_sum](const core::net::link_stats& link)
        {
            ++totals.connections;
            totals.sent_kbps += link.sent_kbps;
            totals.received_kbps += link.received_kbps;
            rtt_sum += link.rtt_ms;
            loss_sum += link.packet_loss_percent;
        };
        for (const std::weak_ptr<core::net::server>& entry : m_servers)
        {
            const std::shared_ptr<core::net::server> server = entry.lock();
            if (server == nullptr || !server->running())
            {
                continue;
            }
            server->update(m_last_time);
            ++totals.servers;
            for (int peer = 0; peer < server->settings().max_clients; ++peer)
            {
                if (server->connected(peer))
                {
                    add(server->stats(peer));
                }
            }
        }
        for (const std::weak_ptr<core::net::client>& entry : m_clients)
        {
            const std::shared_ptr<core::net::client> client = entry.lock();
            if (client == nullptr)
            {
                continue;
            }
            client->update(m_last_time);
            ++totals.clients;
            if (client->status() == core::net::client::state::connected)
            {
                add(client->stats());
            }
        }
        if (totals.connections > 0)
        {
            totals.rtt_ms = rtt_sum / static_cast<float>(totals.connections);
            totals.packet_loss_percent = loss_sum / static_cast<float>(totals.connections);
        }
        m_totals = totals;
        prune(m_replicators);
        // A copy: a replicator's update may make or let go of others (through what it applies to its scene).
        const std::vector<std::weak_ptr<replication::replicator>> replicators = m_replicators;
        for (const std::weak_ptr<replication::replicator>& entry : replicators)
        {
            if (const std::shared_ptr<replication::replicator> replicator = entry.lock())
            {
                replicator->update(m_last_time);
            }
        }
        if (totals.servers > 0 || totals.clients > 0)
        {
            PROFILE_COUNTER("net.sent_kbps", static_cast<double>(totals.sent_kbps));
            PROFILE_COUNTER("net.received_kbps", static_cast<double>(totals.received_kbps));
            PROFILE_COUNTER("net.rtt_ms", static_cast<double>(totals.rtt_ms));
            PROFILE_COUNTER("net.packet_loss_percent", static_cast<double>(totals.packet_loss_percent));
            PROFILE_COUNTER("net.connections", static_cast<double>(totals.connections));
        }
    }
} // namespace runtime
