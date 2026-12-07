// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cstddef>
#include <cstring>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <core/log.hpp>
#include <core/net/transport.hpp>
#include <core/profiler.hpp>
#include <runtime/engine_settings.hpp>
#include <runtime/networking.hpp>
#include <tests/support/test_support.hpp>

// The engine's network hub over the loopback interface, driven with a time
// of the test's own, as the engine's network system drives it with its
// clock.

namespace
{
    namespace net = core::net;

    std::vector<std::byte> bytes(std::string_view text)
    {
        std::vector<std::byte> out(text.size());
        std::memcpy(out.data(), text.data(), text.size());
        return out;
    }
} // namespace

TEST_CASE("network hub: the project's key, timeout and simulated conditions reach its servers and clients")
{
    runtime::network_hub hub;
    CHECK(hub.key() == runtime::network_hub::development_key());

    const net::key secret = net::random_key();
    runtime::network_settings settings;
    settings.key = net::key_to_hex(secret);
    settings.timeout_seconds = 3;
    settings.simulate_latency_ms = 40.0f;
    settings.simulate_loss_percent = 5.0f;
    hub.init(settings);
    CHECK(hub.key() == secret);
    CHECK(hub.transport().timeout_seconds == 3);
    CHECK(hub.conditions().latency_ms == doctest::Approx(40.0f));
    CHECK(hub.replication().rate_hz == doctest::Approx(20.0f));
    CHECK(hub.replication().bytes_per_second == 16000);
    settings.replication_rate_hz = 30.0f;
    settings.replication_bytes_per_second = 9000;
    hub.init(settings);
    CHECK(hub.replication().rate_hz == doctest::Approx(30.0f));
    CHECK(hub.replication().bytes_per_second == 9000);

    std::shared_ptr<net::server> server = hub.host("127.0.0.1", 0, 4);
    REQUIRE(server != nullptr);
    CHECK(server->settings().max_clients == 4);
    CHECK(server->settings().timeout_seconds == 3);
    CHECK(server->simulated().loss_percent == doctest::Approx(5.0f));
    std::shared_ptr<net::client> client = hub.join(server->address(), 5);
    REQUIRE(client != nullptr);
    CHECK(client->simulated().latency_ms == doctest::Approx(40.0f));

    {
        const tests::scoped_log_level quiet{core::logging::verbosity::fatal};
        runtime::network_settings broken;
        broken.key = "not hex";
        hub.init(broken);
        CHECK(hub.key() == runtime::network_hub::development_key());
        hub.init(runtime::network_settings{});
        CHECK(hub.key() == runtime::network_hub::development_key());
        std::string error;
        CHECK(hub.host("nowhere", 0, 4, &error) == nullptr);
        CHECK_FALSE(error.empty());
        CHECK(hub.join("nowhere", 1, &error) == nullptr);
    }
}

TEST_CASE("network hub: its update carries messages, sums the traffic into totals and profiler counters, and quit "
          "closes what is open")
{
    runtime::network_hub hub;
    runtime::network_settings settings;
    settings.key = net::key_to_hex(net::random_key());
    hub.init(settings);
    std::shared_ptr<net::server> server = hub.host("127.0.0.1", 0, 4);
    REQUIRE(server != nullptr);
    std::shared_ptr<net::client> client = hub.join(server->address(), 11);
    REQUIRE(client != nullptr);

    core::profiler::set_recording(true);
    core::profiler::clear();
    // From the time the hub made them at, as its clock would go on.
    double time = hub.now();
    for (int step = 0; step < 600 && client->status() != net::client::state::connected; ++step)
    {
        time += 1.0 / 60.0;
        hub.update(time);
    }
    REQUIRE(client->status() == net::client::state::connected);
    REQUIRE(client->send(net::delivery::reliable, bytes("ready")));
    std::optional<net::message> received;
    for (int step = 0; step < 300 && !received; ++step)
    {
        time += 1.0 / 60.0;
        hub.update(time);
        received = server->receive();
    }
    REQUIRE(received.has_value());
    CHECK(received->payload == bytes("ready"));

    // Enough packets for the bandwidth to be measured.
    for (int step = 0; step < 300; ++step)
    {
        time += 1.0 / 60.0;
        hub.update(time);
    }
    const runtime::network_totals& totals = hub.totals();
    CHECK(totals.servers == 1);
    CHECK(totals.clients == 1);
    CHECK(totals.connections == 2);
    CHECK(totals.sent_kbps > 0.0f);
    CHECK(totals.received_kbps > 0.0f);
#if defined(ALPHAENGINE_PROFILING)
    const core::profiler::capture recorded = core::profiler::snapshot();
    bool sent_counter = false;
    for (const core::profiler::counter_capture& counter : recorded.counters)
    {
        if (std::string_view{counter.name} == "net.sent_kbps" && !counter.samples.empty())
        {
            sent_counter = true;
        }
    }
    CHECK(sent_counter);
#endif

    // A time that goes back is held at the last one.
    hub.update(1.0);
    CHECK(client->status() == net::client::state::connected);

    // A client its owner lets go of leaves the hub; quit closes the server still held.
    client.reset();
    hub.update(time + 1.0);
    CHECK(hub.totals().clients == 0);
    hub.quit();
    CHECK_FALSE(server->running());
    CHECK(hub.totals().servers == 0);
}
