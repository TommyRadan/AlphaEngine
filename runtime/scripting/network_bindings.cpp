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
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

#include <core/log.hpp>
#include <core/math/math.hpp>
#include <core/net/transport.hpp>
#include <runtime/engine_services.hpp>
#include <runtime/networking.hpp>
#include <runtime/node.hpp>
#include <runtime/replication/replicated_component.hpp>
#include <runtime/replication/replication.hpp>
#include <runtime/scene.hpp>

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

    // A replicator as a script holds it: exactly one of the two sides; empty once closed.
    struct replicator_ref
    {
        std::shared_ptr<runtime::replication::server_replicator> server;
        std::shared_ptr<runtime::replication::client_replicator> client;

        runtime::replication::replicator* get() const noexcept
        {
            if (server != nullptr)
            {
                return server.get();
            }
            return client.get();
        }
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

    runtime::replication::replicator& open(const replicator_ref& self)
    {
        runtime::replication::replicator* replicator = self.get();
        if (replicator == nullptr)
        {
            raise("the replicator is closed");
        }
        return *replicator;
    }

    bool is_integer(const sol::object& value)
    {
        lua_State* state = value.lua_state();
        value.push(state);
        const bool integer = lua_isinteger(state, -1) != 0;
        lua_pop(state, 1);
        return integer;
    }

    // A remote call's argument from a Lua value: a boolean, an integer, a number, a string or a vector or
    // quaternion; raises for anything else.
    runtime::field_value argument_of(const sol::object& value, std::size_t index)
    {
        switch (value.get_type())
        {
        case sol::type::boolean:
            return value.as<bool>();
        case sol::type::number:
            if (is_integer(value))
            {
                return value.as<std::int64_t>();
            }
            return value.as<float>();
        case sol::type::string:
            return value.as<std::string>();
        default:
            break;
        }
        if (value.is<core::math::vec2>())
        {
            return value.as<core::math::vec2>();
        }
        if (value.is<core::math::vec3>())
        {
            return value.as<core::math::vec3>();
        }
        if (value.is<core::math::vec4>())
        {
            return value.as<core::math::vec4>();
        }
        if (value.is<core::math::quat>())
        {
            return value.as<core::math::quat>();
        }
        raise("argument " + std::to_string(index) +
              " of a remote call is not a boolean, a number, a string, a vector or a quaternion");
    }

    sol::object lua_of(sol::state_view lua, const runtime::field_value& value)
    {
        return std::visit(
            [&lua](const auto& held) -> sol::object
            {
                using held_type = std::decay_t<decltype(held)>;
                if constexpr (std::is_same_v<held_type, runtime::object_value> ||
                              std::is_same_v<held_type, std::vector<core::math::vec3>>)
                {
                    return sol::make_object(lua, sol::lua_nil);
                }
                else
                {
                    return sol::make_object(lua, held);
                }
            },
            value);
    }

    runtime::node* node_of(const sol::object& value)
    {
        if (value.get_type() == sol::type::lua_nil || value.get_type() == sol::type::none)
        {
            return nullptr;
        }
        if (!value.is<runtime::scripting::node_ref>())
        {
            raise("a remote call is about a node, or nil");
        }
        return &value.as<runtime::scripting::node_ref>().resolve();
    }

    // The values of a Lua array, as a remote call's or an input's arguments.
    std::vector<runtime::field_value> arguments_of(const sol::optional<sol::table>& values)
    {
        std::vector<runtime::field_value> out;
        if (values)
        {
            const std::size_t count = values->size();
            out.reserve(count);
            for (std::size_t i = 1; i <= count; ++i)
            {
                out.push_back(argument_of(values->get<sol::object>(i), i));
            }
        }
        return out;
    }

    runtime::replication::server_replicator& server_side(const replicator_ref& self, const char* method)
    {
        open(self);
        if (self.server == nullptr)
        {
            raise(std::string{"net_replicator:"} + method + " is a server's");
        }
        return *self.server;
    }

    runtime::replication::client_replicator& client_side(const replicator_ref& self, const char* method)
    {
        open(self);
        if (self.client == nullptr)
        {
            raise(std::string{"net_replicator:"} + method + " is a client's");
        }
        return *self.client;
    }

    // A simulation that runs a Lua function, function(node, input, delta); an error is logged once.
    runtime::replication::simulation lua_simulation(sol::protected_function step)
    {
        auto reported = std::make_shared<bool>(false);
        return [step = std::move(step),
                reported](runtime::node& target, std::span<const runtime::field_value> input, double delta)
        {
            sol::state_view lua{step.lua_state()};
            sol::table values = lua.create_table(static_cast<int>(input.size()), 0);
            for (std::size_t i = 0; i < input.size(); ++i)
            {
                values[i + 1] = lua_of(lua, input[i]);
            }
            const sol::protected_function_result result =
                step(runtime::scripting::make_node_ref(target), values, delta);
            if (!result.valid() && !*reported)
            {
                *reported = true;
                const sol::error error = result;
                LOG_ERR("replication: the simulation failed (reported once): %s", error.what());
            }
        };
    }

    sol::table replication_stats_table(sol::state_view lua, const runtime::replication::replication_stats& stats)
    {
        sol::table out = lua.create_table(0, 11);
        out["snapshots"] = stats.snapshots;
        out["snapshot_bytes"] = stats.snapshot_bytes;
        out["largest_snapshot"] = stats.largest_snapshot;
        out["entries"] = stats.entries;
        out["full_entries"] = stats.full_entries;
        out["deferred_entries"] = stats.deferred_entries;
        out["nodes"] = stats.nodes;
        out["rejected"] = stats.rejected;
        out["calls_sent"] = stats.calls_sent;
        out["calls_received"] = stats.calls_received;
        out["inputs_predicted"] = stats.inputs_predicted;
        out["inputs_applied"] = stats.inputs_applied;
        out["inputs_refused"] = stats.inputs_refused;
        out["corrections"] = stats.corrections;
        out["largest_correction"] = stats.largest_correction;
        out["rewinds"] = stats.rewinds;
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

    sol::usertype<replicator_ref> replicator = lua.new_usertype<replicator_ref>("net_replicator", sol::no_constructor);
    replicator["is_server"] = [](const replicator_ref& self) { return self.server != nullptr; };
    replicator["open"] = [](const replicator_ref& self) { return self.get() != nullptr && self.get()->scene_loaded(); };
    // rep:call(node, name[, arguments[, options]]): calls name on the other side (a server: on options.to, a client
    // id, or every client), about node (nil for none), with the arguments array, on options.delivery.
    replicator["call"] = [](const replicator_ref& self,
                            const sol::object& target,
                            const std::string& name,
                            const sol::optional<sol::table>& arguments,
                            const sol::optional<sol::table>& options) -> int
    {
        open(self);
        std::vector<runtime::field_value> values;
        if (arguments)
        {
            const std::size_t count = arguments->size();
            values.reserve(count);
            for (std::size_t i = 1; i <= count; ++i)
            {
                values.push_back(argument_of(arguments->get<sol::object>(i), i));
            }
        }
        net::delivery channel = net::delivery::reliable;
        std::uint64_t to = 0;
        if (options)
        {
            channel = delivery_of(options->get<sol::optional<std::string>>("delivery"));
            to = field_or<std::uint64_t>(*options, "to", 0);
        }
        runtime::node* about = node_of(target);
        if (self.server != nullptr)
        {
            return self.server->call(to, about, name, values, channel);
        }
        return self.client->call(about, name, values, channel) ? 1 : 0;
    };
    replicator["receive"] = [](const replicator_ref& self, sol::this_state state) -> sol::object
    {
        sol::state_view lua{state};
        std::optional<runtime::replication::rpc_call> call = open(self).receive_call();
        if (!call)
        {
            return sol::make_object(lua, sol::lua_nil);
        }
        sol::table out = lua.create_table(0, 6);
        out["name"] = call->name;
        out["id"] = call->node_id;
        if (runtime::node* target = call->target.get())
        {
            out["node"] = runtime::scripting::make_node_ref(*target);
        }
        sol::table arguments = lua.create_table(static_cast<int>(call->arguments.size()), 0);
        for (std::size_t i = 0; i < call->arguments.size(); ++i)
        {
            arguments[i + 1] = lua_of(lua, call->arguments[i]);
        }
        out["arguments"] = arguments;
        out["sender"] = call->sender;
        out["delivery"] = std::string{net::delivery_name(call->channel)};
        return out;
    };
    replicator["node"] = [](const replicator_ref& self, std::uint32_t id) -> sol::optional<runtime::scripting::node_ref>
    {
        open(self);
        runtime::node* found = self.server != nullptr ? self.server->find(id) : self.client->find(id);
        if (found == nullptr)
        {
            return sol::nullopt;
        }
        return runtime::scripting::make_node_ref(*found);
    };
    replicator["id"] = [](const replicator_ref& self, const runtime::scripting::node_ref& target) -> std::uint32_t
    {
        open(self);
        const runtime::replicated_component* component =
            target.resolve().get_component<runtime::replicated_component>();
        return component != nullptr ? component->network_id : 0;
    };
    replicator["stats"] = [](const replicator_ref& self, sol::this_state state)
    {
        sol::table out = replication_stats_table(state, open(self).stats());
        if (self.server != nullptr)
        {
            out["budget"] = self.server->snapshot_budget();
        }
        return out;
    };
    // rep:simulate(fn): the simulation predicted nodes move by, fn(node, input, delta) on both sides; nil for none.
    replicator["simulate"] = [](const replicator_ref& self, const sol::optional<sol::protected_function>& step)
    { open(self).set_simulation(step ? lua_simulation(*step) : runtime::replication::simulation{}); };
    // rep:input(node, input, delta): a client predicts the node it owns by one input (an array) over delta seconds.
    replicator["input"] =
        [](const replicator_ref& self, const node_ref& target, const sol::optional<sol::table>& values, double delta)
    { return client_side(self, "input").input(&target.resolve(), arguments_of(values), delta); };
    replicator["view_time"] = [](const replicator_ref& self) { return client_side(self, "view_time").view_time(); };
    replicator["set_interpolation_delay"] = [](const replicator_ref& self, double seconds)
    { client_side(self, "set_interpolation_delay").set_interpolation_delay(seconds); };
    replicator["time"] = [](const replicator_ref& self) { return server_side(self, "time").time(); };
    // rep:position_at(node or id, time): where a node with a hit radius was at a server time in the last second.
    replicator["position_at"] =
        [](const replicator_ref& self, const sol::object& which, double at) -> sol::optional<core::math::vec3>
    {
        runtime::replication::server_replicator& server = server_side(self, "position_at");
        std::uint32_t id = 0;
        if (which.is<node_ref>())
        {
            const auto* component = which.as<node_ref>().resolve().get_component<runtime::replicated_component>();
            id = component != nullptr ? component->network_id : 0;
        }
        else if (which.get_type() == sol::type::number)
        {
            id = which.as<std::uint32_t>();
        }
        else
        {
            raise("net_replicator:position_at takes a node or a network id");
        }
        const std::optional<core::math::vec3> found = server.position_at(id, at);
        if (!found)
        {
            return sol::nullopt;
        }
        return *found;
    };
    // rep:raycast_at(time, origin, direction, max_distance[, ignore]): the lag-compensated hit test.
    replicator["raycast_at"] = [](const replicator_ref& self,
                                  double at,
                                  const core::math::vec3& origin,
                                  const core::math::vec3& direction,
                                  float max_distance,
                                  const sol::object& ignore,
                                  sol::this_state state) -> sol::object
    {
        runtime::replication::server_replicator& server = server_side(self, "raycast_at");
        std::uint32_t skipped = 0;
        if (ignore.is<node_ref>())
        {
            const auto* component = ignore.as<node_ref>().resolve().get_component<runtime::replicated_component>();
            skipped = component != nullptr ? component->network_id : 0;
        }
        sol::state_view lua{state};
        const std::optional<runtime::replication::rewind_hit> hit =
            server.raycast_at(at, origin, direction, max_distance, skipped);
        if (!hit)
        {
            return sol::make_object(lua, sol::lua_nil);
        }
        sol::table out = lua.create_table(0, 4);
        out["id"] = hit->node_id;
        if (runtime::node* target = hit->target.get())
        {
            out["node"] = runtime::scripting::make_node_ref(*target);
        }
        out["point"] = hit->point;
        out["distance"] = hit->distance;
        return out;
    };
    replicator["close"] = [](replicator_ref& self)
    {
        self.server.reset();
        self.client.reset();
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
    // net.replicate(endpoint, scene[, options]): replicates scene over endpoint (a server or a client from net.host /
    // net.join), at options.rate_hz snapshots a second within options.bytes_per_second per client (the project's
    // networking settings by default); one replicator per endpoint. A client makes the nodes spawned from a prefab
    // under options.parent (the scene's root by default).
    table["replicate"] =
        [owner](const sol::object& endpoint, const scene_ref& world, const sol::optional<sol::table>& options)
    {
        runtime::network_hub& hub = hub_of(*owner);
        runtime::replication::replication_settings settings = hub.replication();
        if (options)
        {
            settings.rate_hz = field_or(*options, "rate_hz", settings.rate_hz);
            settings.bytes_per_second = field_or(*options, "bytes_per_second", settings.bytes_per_second);
        }
        if (settings.rate_hz <= 0.0f || settings.rate_hz > 120.0f || settings.bytes_per_second < 1000)
        {
            raise("replication runs at 1 to 120 snapshots a second with at least 1000 bytes a second");
        }
        runtime::scene& target = world.resolve();
        replicator_ref made;
        if (endpoint.is<server_ref>())
        {
            open(endpoint.as<server_ref>());
            made.server = std::make_shared<runtime::replication::server_replicator>(
                endpoint.as<server_ref>().server, target, settings);
            hub.replicate(made.server);
        }
        else if (endpoint.is<client_ref>())
        {
            open(endpoint.as<client_ref>());
            made.client = std::make_shared<runtime::replication::client_replicator>(
                endpoint.as<client_ref>().client, target, settings);
            if (options)
            {
                const sol::object parent = options->get<sol::object>("parent");
                if (parent.valid() && parent.get_type() != sol::type::lua_nil)
                {
                    if (!parent.is<node_ref>())
                    {
                        raise("net.replicate's parent is a node of the scene");
                    }
                    made.client->set_spawn_parent(&parent.as<node_ref>().resolve());
                }
            }
            hub.replicate(made.client);
        }
        else
        {
            raise("net.replicate replicates over a server (net.host) or a client (net.join)");
        }
        return made;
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
