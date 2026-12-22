// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include <core/os/tcp_socket.hpp>

// The loopback TCP listener and connection, on the loopback interface only.

TEST_CASE("tcp socket: a client connects to a listener on a free port and both ends exchange bytes")
{
    core::os::tcp_listener listener;
    std::string error;
    REQUIRE(listener.listen(0, &error));
    REQUIRE(listener.port() != 0);
    CHECK_FALSE(listener.accept(0).has_value());

    core::os::tcp_connection client = core::os::tcp_connect("127.0.0.1", listener.port(), &error);
    REQUIRE(client.is_open());
    std::optional<core::os::tcp_connection> server = listener.accept(1000);
    REQUIRE(server.has_value());

    REQUIRE(client.send("hello"));
    std::string received;
    for (int attempt = 0; attempt < 100 && received.size() < 5; ++attempt)
    {
        REQUIRE(server->receive(received, 10));
    }
    CHECK(received == "hello");

    // Nothing waiting is no error; a closed peer is.
    std::string nothing;
    CHECK(client.receive(nothing, 0));
    CHECK(nothing.empty());
    client.close();
    bool open = true;
    for (int attempt = 0; attempt < 100 && open; ++attempt)
    {
        open = server->receive(nothing, 10);
    }
    CHECK_FALSE(open);
    CHECK_FALSE(server->is_open());
}

TEST_CASE("tcp socket: connecting to a port nothing listens on fails with a reason, and a host name resolves")
{
    core::os::tcp_listener probe;
    REQUIRE(probe.listen(0));
    const std::uint16_t port = probe.port();
    probe.close();

    std::string error;
    CHECK_FALSE(core::os::tcp_connect("127.0.0.1", port, &error).is_open());
    CHECK_FALSE(error.empty());
    error.clear();
    CHECK_FALSE(core::os::tcp_connect("localhost", port, &error).is_open());
    CHECK_FALSE(error.empty());

    core::os::tcp_listener listener;
    REQUIRE(listener.listen(0));
    CHECK(core::os::tcp_connect("localhost", listener.port(), &error).is_open());
}

TEST_CASE("tcp socket: clients that connect before the listener accepts any of them all get their turn")
{
    core::os::tcp_listener listener;
    REQUIRE(listener.listen(0));
    std::vector<core::os::tcp_connection> clients;
    for (int i = 0; i < 32; ++i)
    {
        std::string error;
        clients.push_back(core::os::tcp_connect("127.0.0.1", listener.port(), &error));
        REQUIRE_MESSAGE(clients.back().is_open(), "client " << i << ": " << error);
    }
    for (std::size_t i = 0; i < clients.size(); ++i)
    {
        CHECK(listener.accept(1000).has_value());
    }
}
