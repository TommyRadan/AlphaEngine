// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include <core/log.hpp>
#include <core/net/transport.hpp>
#include <tests/support/test_support.hpp>

// The network transport over the loopback interface: a server and its
// clients in one process, on real UDP sockets bound to 127.0.0.1, with the
// time each side is given advanced by the test, so resends, timeouts and the
// simulated latency follow it rather than the clock.

namespace
{
    namespace net = core::net;

    constexpr double k_step = 1.0 / 60.0;

    // A server on an ephemeral port of 127.0.0.1 and the time both sides run at.
    struct loopback
    {
        explicit loopback(net::transport_settings settings = {}) : server{settings}, settings{settings}
        {
            REQUIRE(server.start("127.0.0.1", 0, secret, time));
            REQUIRE(server.port() != 0);
        }

        std::string address() const
        {
            return "127.0.0.1:" + std::to_string(server.port());
        }

        // Advances both sides, and every client given, by @p steps frames.
        void run(int steps, std::initializer_list<net::client*> clients)
        {
            for (int step = 0; step < steps; ++step)
            {
                time += k_step;
                for (net::client* each : clients)
                {
                    each->update(time);
                }
                server.update(time);
            }
        }

        // Runs until @p each is connected, for at most ten simulated seconds.
        void connect(net::client& each, std::uint64_t id)
        {
            REQUIRE(each.connect(address(), secret, id, time));
            for (int step = 0; step < 600 && each.status() == net::client::state::connecting; ++step)
            {
                run(1, {&each});
            }
            REQUIRE(each.status() == net::client::state::connected);
        }

        net::key secret = net::random_key();
        double time{100.0};
        net::server server;
        net::transport_settings settings;
    };

    std::vector<std::byte> bytes(std::string_view text)
    {
        std::vector<std::byte> out(text.size());
        std::memcpy(out.data(), text.data(), text.size());
        return out;
    }

    std::string text(const std::vector<std::byte>& payload)
    {
        return std::string{reinterpret_cast<const char*>(payload.data()), payload.size()};
    }

    std::vector<std::byte> numbered(std::uint32_t number)
    {
        std::vector<std::byte> out(sizeof(number));
        std::memcpy(out.data(), &number, sizeof(number));
        return out;
    }

    std::uint32_t number_of(const std::vector<std::byte>& payload)
    {
        std::uint32_t number = 0;
        REQUIRE(payload.size() == sizeof(number));
        std::memcpy(&number, payload.data(), sizeof(number));
        return number;
    }
} // namespace

TEST_CASE("net transport: a key is random, and round-trips through its hexadecimal form")
{
    const net::key first = net::random_key();
    const net::key second = net::random_key();
    CHECK(first != second);
    const std::string hex = net::key_to_hex(first);
    CHECK(hex.size() == 64);
    CHECK(net::key_from_hex(hex) == first);
    std::string upper = hex;
    for (char& c : upper)
    {
        c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    }
    CHECK(net::key_from_hex(upper) == first);
    CHECK_FALSE(net::key_from_hex(hex.substr(2)).has_value());
    CHECK_FALSE(net::key_from_hex(std::string(64, 'g')).has_value());
    CHECK(net::delivery_name(net::delivery::unreliable) == "unreliable");
    CHECK(net::state_name(net::client::state::failed) == "failed");
}

TEST_CASE("net transport: a client connects and both sides exchange reliable and unreliable messages")
{
    loopback net_link;
    net::client player;
    CHECK(player.status() == net::client::state::disconnected);
    net_link.connect(player, 42);

    const std::optional<net::peer_event> joined = net_link.server.poll_event();
    REQUIRE(joined.has_value());
    CHECK(joined->what == net::peer_event::kind::connected);
    CHECK(joined->client_id == 42);
    const int peer = joined->peer;
    CHECK(net_link.server.connected(peer));
    CHECK(net_link.server.connected_count() == 1);
    CHECK(net_link.server.client_id(peer) == 42);
    CHECK_FALSE(net_link.server.poll_event().has_value());

    REQUIRE(player.send(net::delivery::reliable, bytes("hello server")));
    REQUIRE(player.send(net::delivery::unreliable, bytes("ping")));
    REQUIRE(net_link.server.send(peer, net::delivery::reliable, bytes("hello client")));
    REQUIRE(net_link.server.broadcast(net::delivery::unreliable, bytes("pong")) == 1);
    net_link.run(10, {&player});

    std::vector<std::string> at_server;
    while (std::optional<net::message> received = net_link.server.receive())
    {
        CHECK(received->peer == peer);
        at_server.push_back(std::string{net::delivery_name(received->channel)} + ":" + text(received->payload));
    }
    CHECK(at_server.size() == 2);
    CHECK(std::find(at_server.begin(), at_server.end(), "reliable:hello server") != at_server.end());
    CHECK(std::find(at_server.begin(), at_server.end(), "unreliable:ping") != at_server.end());
    std::vector<std::string> at_client;
    while (std::optional<net::message> received = player.receive())
    {
        CHECK(received->peer == -1);
        at_client.push_back(std::string{net::delivery_name(received->channel)} + ":" + text(received->payload));
    }
    CHECK(at_client.size() == 2);
    CHECK(std::find(at_client.begin(), at_client.end(), "reliable:hello client") != at_client.end());
    CHECK(std::find(at_client.begin(), at_client.end(), "unreliable:pong") != at_client.end());

    // The connection's statistics count its packets; its bandwidth is measured over the older half of the last 256
    // packets, so after a few seconds of them.
    net_link.run(60 * 5, {&player});
    const net::link_stats server_side = net_link.server.stats(peer);
    const net::link_stats client_side = player.stats();
    CHECK(server_side.packets_sent > 0);
    CHECK(server_side.packets_received > 0);
    CHECK(client_side.packets_acked > 0);
    CHECK(client_side.sent_kbps > 0.0f);
    CHECK(net_link.server.stats(peer + 1).packets_sent == 0);

    // A client that leaves is seen to leave.
    player.disconnect();
    CHECK(player.status() == net::client::state::disconnected);
    net_link.run(10, {&player});
    const std::optional<net::peer_event> left = net_link.server.poll_event();
    REQUIRE(left.has_value());
    CHECK(left->what == net::peer_event::kind::disconnected);
    CHECK(left->peer == peer);
    CHECK(net_link.server.connected_count() == 0);
}

TEST_CASE("net transport: under simulated loss, latency and jitter, every reliable message arrives once and in order")
{
    loopback net_link;
    net::client player;
    net_link.connect(player, 7);
    const int peer = net_link.server.poll_event()->peer;
    const net::conditions bad{120.0f, 30.0f, 25.0f, 5.0f};
    net_link.server.set_conditions(bad);
    player.set_conditions(bad);
    CHECK(player.simulated().loss_percent == doctest::Approx(25.0f));
    CHECK(bad.any());
    CHECK_FALSE(net::conditions{}.any());

    constexpr std::uint32_t k_count = 200;
    std::vector<std::uint32_t> reliable_in;
    std::uint32_t unreliable_in = 0;
    std::uint32_t sent = 0;
    for (int step = 0; step < 60 * 30 && reliable_in.size() < k_count; ++step)
    {
        // Four of each kind a frame, until all are sent.
        for (int each = 0; each < 4 && sent < k_count; ++each, ++sent)
        {
            REQUIRE(player.send(net::delivery::reliable, numbered(sent)));
            REQUIRE(player.send(net::delivery::unreliable, numbered(sent)));
        }
        net_link.run(1, {&player});
        while (std::optional<net::message> received = net_link.server.receive())
        {
            CHECK(received->peer == peer);
            if (received->channel == net::delivery::reliable)
            {
                reliable_in.push_back(number_of(received->payload));
            }
            else
            {
                ++unreliable_in;
            }
        }
    }
    REQUIRE(reliable_in.size() == k_count);
    for (std::uint32_t index = 0; index < k_count; ++index)
    {
        CHECK(reliable_in[index] == index);
    }
    // A quarter of the packets are dropped (a few are duplicated), so some unreliable messages are lost.
    CHECK(unreliable_in > 0);
    CHECK(unreliable_in < k_count);
    // The latency is seen in the round trip, and the loss in the statistics.
    net_link.run(120, {&player});
    CHECK(player.stats().rtt_ms > 150.0f);
    CHECK(player.stats().packet_loss_percent > 5.0f);
    CHECK(player.status() == net::client::state::connected);
}

TEST_CASE("net transport: a reliable payload past a packet goes as a block, and a payload too large for its channel is "
          "refused")
{
    loopback net_link;
    net::client player;
    net_link.connect(player, 9);
    const int peer = net_link.server.poll_event()->peer;
    net_link.server.set_conditions({50.0f, 10.0f, 10.0f, 0.0f});

    std::vector<std::byte> level(100 * 1024);
    for (std::size_t index = 0; index < level.size(); ++index)
    {
        level[index] = static_cast<std::byte>((index * 31 + 7) & 0xff);
    }
    REQUIRE(net_link.server.send(peer, net::delivery::reliable, level));
    REQUIRE(net_link.server.send(peer, net::delivery::reliable, bytes("after the level")));
    std::vector<net::message> received;
    for (int step = 0; step < 60 * 20 && received.size() < 2; ++step)
    {
        net_link.run(1, {&player});
        while (std::optional<net::message> next = player.receive())
        {
            received.push_back(std::move(*next));
        }
    }
    REQUIRE(received.size() == 2);
    CHECK(received[0].payload == level);
    CHECK(text(received[1].payload) == "after the level");

    // The edges: an unreliable payload past inline_capacity, a reliable one past the block size, a free slot.
    const std::vector<std::byte> large(net::inline_capacity + 1);
    CHECK(player.send(net::delivery::unreliable, std::vector<std::byte>(net::inline_capacity)));
    CHECK_FALSE(player.send(net::delivery::unreliable, large));
    CHECK(player.send(net::delivery::reliable, large));
    CHECK_FALSE(player.send(net::delivery::reliable, std::vector<std::byte>(net_link.settings.max_block_bytes + 1)));
    CHECK_FALSE(net_link.server.send(peer + 1, net::delivery::reliable, bytes("nobody")));
    CHECK(player.send(net::delivery::reliable, {}));
}

TEST_CASE("net transport: a wrong key, a full server, a stopped server and silence end or refuse connections")
{
    const tests::scoped_log_level quiet{core::logging::verbosity::fatal};
    net::transport_settings one_slot;
    one_slot.max_clients = 1;
    one_slot.timeout_seconds = 2;
    loopback net_link{one_slot};

    // A token made with another key is never answered: the request times out.
    net::client stranger{one_slot};
    REQUIRE(stranger.connect(net_link.address(), net::random_key(), 1, net_link.time));
    net_link.run(60 * 8, {&stranger});
    CHECK(stranger.status() == net::client::state::failed);
    CHECK(stranger.failure().find("timed out") != std::string::npos);
    CHECK(net_link.server.connected_count() == 0);

    // The one slot is taken, so the next client is denied.
    net::client first{one_slot};
    net_link.connect(first, 1);
    net::client second{one_slot};
    REQUIRE(second.connect(net_link.address(), net_link.secret, 2, net_link.time));
    net_link.run(60 * 3, {&first, &second});
    CHECK(second.status() == net::client::state::failed);
    CHECK(second.failure() == "connection denied");
    CHECK(first.status() == net::client::state::connected);

    // A client that falls silent times out on the server.
    while (net_link.server.poll_event())
    {
    }
    net_link.run(60 * 3, {});
    const std::optional<net::peer_event> timed_out = net_link.server.poll_event();
    REQUIRE(timed_out.has_value());
    CHECK(timed_out->what == net::peer_event::kind::disconnected);

    // A stopped server ends its clients' connections.
    net::client third{one_slot};
    net_link.connect(third, 3);
    net_link.server.stop();
    CHECK_FALSE(net_link.server.running());
    CHECK(net_link.server.port() == 0);
    net_link.run(60, {&third});
    for (int step = 0; step < 60 * 3; ++step)
    {
        net_link.time += k_step;
        third.update(net_link.time);
    }
    CHECK(third.status() == net::client::state::failed);
    CHECK_FALSE(third.failure().empty());
}

TEST_CASE("net transport: an address that is not one, a client id of 0 and a taken port are refused with the reason")
{
    const tests::scoped_log_level quiet{core::logging::verbosity::fatal};
    const net::key secret = net::random_key();
    net::server server;
    std::string error;
    CHECK_FALSE(server.start("not an address", 0, secret, 0.0, &error));
    CHECK(error.find("not an IPv4 or IPv6 address") != std::string::npos);
    CHECK_FALSE(server.running());
    CHECK(server.address().empty());

    REQUIRE(server.start("127.0.0.1", 0, secret, 0.0, &error));
    CHECK(server.address() == "127.0.0.1:" + std::to_string(server.port()));
    net::server rival;
    CHECK_FALSE(rival.start("127.0.0.1", server.port(), secret, 0.0, &error));
    CHECK(error.find("could not listen") != std::string::npos);

    net::client player;
    CHECK_FALSE(player.connect("nowhere", secret, 1, 0.0, &error));
    CHECK(error.find("not an address and port") != std::string::npos);
    CHECK_FALSE(player.connect("127.0.0.1", secret, 1, 0.0, &error));
    CHECK_FALSE(player.connect(server.address(), secret, 0, 0.0, &error));
    CHECK(error.find("other than 0") != std::string::npos);
    CHECK(player.status() == net::client::state::disconnected);
    CHECK_FALSE(player.send(net::delivery::reliable, bytes("nobody listens")));
    CHECK(player.stats().packets_sent == 0);
}

TEST_CASE("net transport: a message filter takes the messages it claims before receive, on either side")
{
    loopback link;
    net::client client{link.settings};
    CHECK(client.id() == 0);
    link.connect(client, 21);
    CHECK(client.id() == 21);

    std::vector<std::vector<std::byte>> taken_by_server;
    std::vector<std::vector<std::byte>> taken_by_client;
    const auto claims = [](const net::message& received)
    { return !received.payload.empty() && received.payload.front() == std::byte{'#'}; };
    link.server.set_message_filter(
        [&](net::message& received)
        {
            if (!claims(received))
            {
                return false;
            }
            taken_by_server.push_back(received.payload);
            return true;
        });
    client.set_message_filter(
        [&](net::message& received)
        {
            if (!claims(received))
            {
                return false;
            }
            taken_by_client.push_back(received.payload);
            return true;
        });

    REQUIRE(client.send(net::delivery::reliable, bytes("#mine")));
    REQUIRE(client.send(net::delivery::reliable, bytes("yours")));
    REQUIRE(link.server.send(0, net::delivery::unreliable, bytes("#mine too")));
    link.run(60, {&client});
    CHECK(taken_by_server == std::vector<std::vector<std::byte>>{bytes("#mine")});
    CHECK(taken_by_client == std::vector<std::vector<std::byte>>{bytes("#mine too")});
    const std::optional<net::message> left = link.server.receive();
    REQUIRE(left.has_value());
    CHECK(left->payload == bytes("yours"));
    CHECK_FALSE(link.server.receive().has_value());
    CHECK_FALSE(client.receive().has_value());

    // Without a filter, everything is the game's again.
    link.server.set_message_filter({});
    REQUIRE(client.send(net::delivery::reliable, bytes("#again")));
    link.run(60, {&client});
    const std::optional<net::message> again = link.server.receive();
    REQUIRE(again.has_value());
    CHECK(again->payload == bytes("#again"));
}
