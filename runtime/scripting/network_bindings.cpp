// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file network_bindings.cpp
 * @brief Lua's @c net table: servers and clients on the network transport,
 *        made by the engine's network hub (runtime/networking.hpp).
 */

#include <runtime/scripting/lua_state.hpp>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <random>
#include <span>
#include <string>

#include <core/net/transport.hpp>
#include <runtime/engine_services.hpp>
#include <runtime/networking.hpp>

namespace
{
    using runtime::scripting::raise;
    namespace net = core::net;

    // A server or a client as a script holds it; empty once closed.
    struct server_ref
    {
        std::shared_ptr<net::server> server;
    };

    struct client_ref
    {
        std::shared_ptr<net::client> client;
    };

    runtime::network_hub& hub_of(const runtime::script_host::state& host)
    {
        if (host.services == nullptr || host.services->network == nullptr)
        {
            raise("there is no networking to open a server or client on");
        }
        return *host.services->network;
    }

    net::server& open(const server_ref& self)
    {
        if (self.server == nullptr)
        {
            raise("the server is closed");
        }
        return *self.server;
    }

    net::client& open(const client_ref& self)
    {
        if (self.client == nullptr)
        {
            raise("the client is closed");
        }
        return *self.client;
    }

    // The channel a send names: "reliable" (the default) or "unreliable".
    net::delivery delivery_of(const sol::optional<std::string>& name)
    {
        if (!name || *name == "reliable")
        {
            return net::delivery::reliable;
        }
        if (*name == "unreliable")
        {
            return net::delivery::unreliable;
        }
        raise("'" + *name + "' is not a delivery: \"reliable\" or \"unreliable\"");
    }

    std::span<const std::byte> bytes_of(const std::string& data)
    {
        return {reinterpret_cast<const std::byte*>(data.data()), data.size()};
    }

    sol::object message_table(sol::state_view lua, const std::optional<net::message>& received, bool with_peer)
    {
        if (!received)
        {
            return sol::make_object(lua, sol::lua_nil);
        }
        sol::table out = lua.create_table(0, 3);
        if (with_peer)
        {
            out["peer"] = received->peer;
        }
        out["data"] = std::string{reinterpret_cast<const char*>(received->payload.data()), received->payload.size()};
        out["delivery"] = std::string{net::delivery_name(received->channel)};
        return out;
    }

    sol::table stats_table(sol::state_view lua, const net::link_stats& stats)
    {
        sol::table out = lua.create_table(0, 10);
        out["rtt_ms"] = stats.rtt_ms;
        out["min_rtt_ms"] = stats.min_rtt_ms;
        out["jitter_ms"] = stats.jitter_ms;
        out["packet_loss_percent"] = stats.packet_loss_percent;
        out["sent_kbps"] = stats.sent_kbps;
        out["received_kbps"] = stats.received_kbps;
        out["acked_kbps"] = stats.acked_kbps;
        out["packets_sent"] = stats.packets_sent;
        out["packets_received"] = stats.packets_received;
        out["packets_acked"] = stats.packets_acked;
        return out;
    }

    /**
     * @brief The field @p key of @p fields, or @p fallback when the field is absent or not a @p T.
     *
     * The key reaches sol2 as a pointer, not a string literal: with a literal key GCC's optimiser reports a false
     * out-of-bounds read inside sol2's field lookup (-Warray-bounds), an error with warnings as errors.
     */
    template<typename T>
    T field_or(const sol::table& fields, const char* key, T fallback)
    {
        return fields.get_or<T>(key, fallback);
    }

    // Conditions from a table of latency_ms, jitter_ms, loss_percent and duplicate_percent, each 0 when absent.
    net::conditions conditions_of(const sol::table& fields)
    {
        net::conditions out;
        out.latency_ms = field_or(fields, "latency_ms", 0.0f);
        out.jitter_ms = field_or(fields, "jitter_ms", 0.0f);
        out.loss_percent = field_or(fields, "loss_percent", 0.0f);
        out.duplicate_percent = field_or(fields, "duplicate_percent", 0.0f);
        if (out.latency_ms < 0.0f || out.jitter_ms < 0.0f || out.loss_percent < 0.0f || out.loss_percent > 100.0f ||
            out.duplicate_percent < 0.0f || out.duplicate_percent > 100.0f)
        {
            raise("network conditions are delays of 0 or more and percentages from 0 to 100");
        }
        return out;
    }

    std::uint64_t random_client_id()
    {
        std::random_device device;
        std::uint64_t id = 0;
        while (id == 0)
        {
            id = (static_cast<std::uint64_t>(device()) << 32) | device();
        }
        return id;
    }
} // namespace

void runtime::scripting::bind_networking(script_host::state& host)
{
    sol::state& lua = host.lua;
    const script_host::state* owner = &host;

    sol::usertype<server_ref> server = lua.new_usertype<server_ref>("net_server", sol::no_constructor);
    server["port"] = [](const server_ref& self) { return open(self).port(); };
    server["address"] = [](const server_ref& self) { return open(self).address(); };
    server["running"] = [](const server_ref& self) { return self.server != nullptr && self.server->running(); };
    server["connected_count"] = [](const server_ref& self) { return open(self).connected_count(); };
    server["connected"] = [](const server_ref& self, int peer) { return open(self).connected(peer); };
    server["client_id"] = [](const server_ref& self, int peer) { return open(self).client_id(peer); };
    server["send"] =
        [](const server_ref& self, int peer, const std::string& data, const sol::optional<std::string>& mode)
    { return open(self).send(peer, delivery_of(mode), bytes_of(data)); };
    server["broadcast"] = [](const server_ref& self, const std::string& data, const sol::optional<std::string>& mode)
    { return open(self).broadcast(delivery_of(mode), bytes_of(data)); };
    server["receive"] = [](const server_ref& self, sol::this_state state)
    { return message_table(state, open(self).receive(), true); };
    server["poll"] = [](const server_ref& self, sol::this_state state) -> sol::object
    {
        const std::optional<net::peer_event> event = open(self).poll_event();
        sol::state_view view{state};
        if (!event)
        {
            return sol::make_object(view, sol::lua_nil);
        }
        sol::table out = view.create_table(0, 3);
        out["event"] = event->what == net::peer_event::kind::connected ? "connected" : "disconnected";
        out["peer"] = event->peer;
        out["id"] = event->client_id;
        return out;
    };
    server["stats"] = [](const server_ref& self, int peer, sol::this_state state)
    { return stats_table(state, open(self).stats(peer)); };
    server["set_conditions"] = [](const server_ref& self, const sol::table& fields)
    { open(self).set_conditions(conditions_of(fields)); };
    server["disconnect"] = [](const server_ref& self, int peer) { open(self).disconnect(peer); };
    server["close"] = [](server_ref& self)
    {
        if (self.server != nullptr)
        {
            self.server->stop();
            self.server.reset();
        }
    };

    sol::usertype<client_ref> client = lua.new_usertype<client_ref>("net_client", sol::no_constructor);
    client["status"] = [](const client_ref& self) {
        return self.client != nullptr ? std::string{net::state_name(self.client->status())}
                                      : std::string{"disconnected"};
    };
    client["failure"] = [](const client_ref& self) { return open(self).failure(); };
    client["send"] = [](const client_ref& self, const std::string& data, const sol::optional<std::string>& mode)
    { return open(self).send(delivery_of(mode), bytes_of(data)); };
    client["receive"] = [](const client_ref& self, sol::this_state state)
    { return message_table(state, open(self).receive(), false); };
    client["stats"] = [](const client_ref& self, sol::this_state state)
    { return stats_table(state, open(self).stats()); };
    client["set_conditions"] = [](const client_ref& self, const sol::table& fields)
    { open(self).set_conditions(conditions_of(fields)); };
    client["close"] = [](client_ref& self)
    {
        if (self.client != nullptr)
        {
            self.client->disconnect();
            self.client.reset();
        }
    };

    sol::table table = lua.create_named_table("net");
    // net.host([options]): a server on options.address (127.0.0.1 by default) and options.port (0, a free one,
    // by default) for up to options.max_clients clients (8); raises when it cannot listen.
    table["host"] = [owner](sol::optional<sol::table> options)
    {
        std::string address = "127.0.0.1";
        int port = 0;
        int max_clients = 8;
        if (options)
        {
            address = field_or(*options, "address", address);
            port = field_or(*options, "port", port);
            max_clients = field_or(*options, "max_clients", max_clients);
        }
        if (port < 0 || port > 65535)
        {
            raise("a port is from 0 to 65535");
        }
        std::string error;
        std::shared_ptr<net::server> made =
            hub_of(*owner).host(address, static_cast<std::uint16_t>(port), max_clients, &error);
        if (made == nullptr)
        {
            raise(error);
        }
        return server_ref{std::move(made)};
    };
    // net.join(address[, options]): a client connecting to "address:port" as options.id (a random id by default);
    // raises when the address is not one. Its status() follows the connection.
    table["join"] = [owner](const std::string& address, sol::optional<sol::table> options)
    {
        std::uint64_t id = options ? field_or<std::uint64_t>(*options, "id", 0) : 0;
        if (id == 0)
        {
            id = random_client_id();
        }
        std::string error;
        std::shared_ptr<net::client> made = hub_of(*owner).join(address, id, &error);
        if (made == nullptr)
        {
            raise(error);
        }
        return client_ref{std::move(made)};
    };
    // net.totals(): every open server's and client's traffic, summed (runtime::network_totals).
    table["totals"] = [owner](sol::this_state state)
    {
        const network_totals& totals = hub_of(*owner).totals();
        sol::state_view view{state};
        sol::table out = view.create_table(0, 7);
        out["servers"] = totals.servers;
        out["clients"] = totals.clients;
        out["connections"] = totals.connections;
        out["sent_kbps"] = totals.sent_kbps;
        out["received_kbps"] = totals.received_kbps;
        out["rtt_ms"] = totals.rtt_ms;
        out["packet_loss_percent"] = totals.packet_loss_percent;
        return out;
    };
}
