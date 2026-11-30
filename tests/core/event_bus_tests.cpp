// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

#include <core/event_engine.hpp>
#include <core/subscription.hpp>

namespace
{
    struct ping
    {
        int value;
    };

    struct pong
    {
        int value;
    };
} // namespace

TEST_CASE("event_bus: emit reaches every listener of the type, in subscription order")
{
    core::event_bus bus;
    std::vector<std::string> calls;
    const core::subscription first =
        bus.subscribe<ping>([&](const ping& e) { calls.push_back("first:" + std::to_string(e.value)); });
    const core::subscription second =
        bus.subscribe<ping>([&](const ping& e) { calls.push_back("second:" + std::to_string(e.value)); });
    const core::subscription other = bus.subscribe<pong>([&](const pong&) { calls.push_back("pong"); });

    bus.emit<ping>(3);
    CHECK(calls == std::vector<std::string>{"first:3", "second:3"});

    calls.clear();
    bus.emit<pong>(0);
    CHECK(calls == std::vector<std::string>{"pong"});
}

TEST_CASE("event_bus: the token decides how long a listener lives")
{
    core::event_bus bus;
    int calls = 0;

    SUBCASE("destroying the token unsubscribes")
    {
        {
            const core::subscription token = bus.subscribe<ping>([&](const ping&) { ++calls; });
            bus.emit<ping>(0);
        }
        bus.emit<ping>(0);
        CHECK(calls == 1);
    }

    SUBCASE("reset unsubscribes and empties the token")
    {
        core::subscription token = bus.subscribe<ping>([&](const ping&) { ++calls; });
        CHECK(static_cast<bool>(token));
        token.reset();
        CHECK_FALSE(static_cast<bool>(token));
        CHECK(token.id() == 0);
        bus.emit<ping>(0);
        CHECK(calls == 0);
    }

    SUBCASE("release keeps the listener until it is unsubscribed by id")
    {
        std::uint64_t id = 0;
        {
            core::subscription token = bus.subscribe<ping>([&](const ping&) { ++calls; });
            id = token.release();
            CHECK_FALSE(static_cast<bool>(token));
        }
        REQUIRE(id != 0);
        bus.emit<ping>(0);
        CHECK(calls == 1);
        bus.unsubscribe(id);
        bus.emit<ping>(0);
        CHECK(calls == 1);
        // Unknown, repeated and zero ids are no-ops.
        bus.unsubscribe(id);
        bus.unsubscribe(0);
    }

    SUBCASE("moving the token moves the ownership")
    {
        core::subscription moved;
        {
            core::subscription token = bus.subscribe<ping>([&](const ping&) { ++calls; });
            moved = std::move(token);
        }
        bus.emit<ping>(0);
        CHECK(calls == 1);
        moved.reset();
        bus.emit<ping>(0);
        CHECK(calls == 1);
    }

    SUBCASE("a null listener gives an empty token")
    {
        const core::subscription token = bus.subscribe<ping>(std::function<void(const ping&)>{});
        CHECK_FALSE(static_cast<bool>(token));
        bus.emit<ping>(0);
    }
}

TEST_CASE("event_bus: a listener subscribed during a dispatch first fires on the next emit")
{
    core::event_bus bus;
    std::vector<std::string> calls;
    core::subscription late;
    const core::subscription adder = bus.subscribe<ping>(
        [&](const ping&)
        {
            calls.push_back("adder");
            if (!late)
            {
                late = bus.subscribe<ping>([&](const ping&) { calls.push_back("late"); });
            }
        });

    bus.emit<ping>(0);
    CHECK(calls == std::vector<std::string>{"adder"});

    calls.clear();
    bus.emit<ping>(0);
    CHECK(calls == std::vector<std::string>{"adder", "late"});
}

TEST_CASE("event_bus: a listener unsubscribed during a dispatch is skipped for the rest of it")
{
    core::event_bus bus;
    std::vector<std::string> calls;
    core::subscription victim;
    const core::subscription killer = bus.subscribe<ping>(
        [&](const ping&)
        {
            calls.push_back("killer");
            victim.reset();
        });
    victim = bus.subscribe<ping>([&](const ping&) { calls.push_back("victim"); });

    bus.emit<ping>(0);
    CHECK(calls == std::vector<std::string>{"killer"});

    calls.clear();
    bus.emit<ping>(0);
    CHECK(calls == std::vector<std::string>{"killer"});
}

TEST_CASE("event_bus: a listener may unsubscribe itself; its state outlives its own call")
{
    core::event_bus bus;
    auto state = std::make_shared<int>(0);
    const std::weak_ptr<int> watch = state;
    int calls = 0;
    bool alive_during_call = false;
    core::subscription self;
    self = bus.subscribe<ping>(
        [&, state](const ping&)
        {
            ++calls;
            self.reset();
            // The callable (and its capture) must not have been destroyed under the running call.
            alive_during_call = !watch.expired() && *state == 0;
        });
    state.reset();
    CHECK_FALSE(watch.expired());

    bus.emit<ping>(0);
    CHECK(calls == 1);
    CHECK(alive_during_call);
    // Applied once the dispatch returned.
    CHECK(watch.expired());

    bus.emit<ping>(0);
    CHECK(calls == 1);
}

TEST_CASE("event_bus: a listener subscribed and unsubscribed within one dispatch never fires")
{
    core::event_bus bus;
    int late_calls = 0;
    const core::subscription adder = bus.subscribe<ping>(
        [&](const ping&)
        {
            core::subscription temporary = bus.subscribe<ping>([&](const ping&) { ++late_calls; });
            // Dropped at the end of this scope, inside the dispatch.
        });

    bus.emit<ping>(0);
    bus.emit<ping>(0);
    CHECK(late_calls == 0);
}

TEST_CASE("event_bus: listeners may emit, and nested dispatches run to completion in place")
{
    core::event_bus bus;
    std::vector<std::string> calls;
    const core::subscription on_ping = bus.subscribe<ping>(
        [&](const ping& e)
        {
            calls.push_back("ping:" + std::to_string(e.value));
            if (e.value > 0)
            {
                bus.emit<pong>(e.value);
                bus.emit<ping>(e.value - 1);
            }
        });
    const core::subscription on_pong =
        bus.subscribe<pong>([&](const pong& e) { calls.push_back("pong:" + std::to_string(e.value)); });

    bus.emit<ping>(2);
    CHECK(calls == std::vector<std::string>{"ping:2", "pong:2", "ping:1", "pong:1", "ping:0"});
}

TEST_CASE("event_bus: enqueue buffers events until flush, which delivers them in FIFO order")
{
    core::event_bus bus;
    std::vector<std::string> calls;
    const core::subscription on_ping =
        bus.subscribe<ping>([&](const ping& e) { calls.push_back("ping:" + std::to_string(e.value)); });
    const core::subscription on_pong =
        bus.subscribe<pong>([&](const pong& e) { calls.push_back("pong:" + std::to_string(e.value)); });

    bus.enqueue<ping>(1);
    bus.enqueue<pong>(2);
    bus.enqueue<ping>(3);
    CHECK(calls.empty());

    bus.flush();
    CHECK(calls == std::vector<std::string>{"ping:1", "pong:2", "ping:3"});

    calls.clear();
    bus.flush();
    CHECK(calls.empty());
}

TEST_CASE("event_bus: an event enqueued during a flush waits for the next flush")
{
    core::event_bus bus;
    std::vector<int> seen;
    const core::subscription on_ping = bus.subscribe<ping>(
        [&](const ping& e)
        {
            seen.push_back(e.value);
            if (e.value < 3)
            {
                bus.enqueue<ping>(e.value + 1);
            }
        });

    bus.enqueue<ping>(1);
    bus.flush();
    CHECK(seen == std::vector<int>{1});
    bus.flush();
    CHECK(seen == std::vector<int>{1, 2});
    bus.flush();
    CHECK(seen == std::vector<int>{1, 2, 3});
    bus.flush();
    CHECK(seen == std::vector<int>{1, 2, 3});
}

TEST_CASE("event_bus: a throwing listener propagates out of emit and leaves the bus usable")
{
    core::event_bus bus;
    std::vector<std::string> calls;
    core::subscription late;
    bool throw_next = true;
    const core::subscription thrower = bus.subscribe<ping>(
        [&](const ping&)
        {
            calls.push_back("thrower");
            if (!late)
            {
                late = bus.subscribe<ping>([&](const ping&) { calls.push_back("late"); });
            }
            if (throw_next)
            {
                throw_next = false;
                throw std::runtime_error{"listener failed"};
            }
        });
    const core::subscription after = bus.subscribe<ping>([&](const ping&) { calls.push_back("after"); });

    CHECK_THROWS_AS(bus.emit<ping>(0), std::runtime_error);
    CHECK(calls == std::vector<std::string>{"thrower"});

    // The subscription made before the throw was applied as the dispatch unwound, and the bus no longer
    // considers itself mid-dispatch: a new listener is added at once.
    calls.clear();
    bus.emit<ping>(0);
    CHECK(calls == std::vector<std::string>{"thrower", "after", "late"});

    int direct_calls = 0;
    const core::subscription direct = bus.subscribe<pong>([&](const pong&) { ++direct_calls; });
    bus.emit<pong>(0);
    CHECK(direct_calls == 1);
}

TEST_CASE("event_bus: a token that outlives its bus does nothing when it goes")
{
    std::optional<core::subscription> token;
    {
        core::event_bus bus;
        token = bus.subscribe<ping>([](const ping&) {});
        CHECK(static_cast<bool>(*token));
    }
    token->reset();
    CHECK_FALSE(static_cast<bool>(*token));
}

TEST_CASE("event_bus: quit drops every listener and queued event")
{
    core::event_bus bus;
    int calls = 0;
    const core::subscription token = bus.subscribe<ping>([&](const ping&) { ++calls; });
    bus.enqueue<ping>(0);
    bus.quit();

    bus.flush();
    bus.emit<ping>(0);
    CHECK(calls == 0);
}

TEST_CASE("event_bus: listeners removed in any order leave the rest firing in subscription order")
{
    constexpr int k_listener_count = 64;
    core::event_bus bus;
    std::vector<int> calls;
    std::vector<core::subscription> tokens;
    for (int i = 0; i < k_listener_count; ++i)
    {
        tokens.push_back(bus.subscribe<ping>([&calls, i](const ping&) { calls.push_back(i); }));
    }

    // Every third listener goes, back to front, then the first and the last.
    for (int i = k_listener_count - 1; i >= 0; i -= 3)
    {
        tokens[static_cast<std::size_t>(i)].reset();
    }
    tokens.front().reset();
    tokens.back().reset();

    std::vector<int> expected;
    for (int i = 0; i < k_listener_count; ++i)
    {
        if (static_cast<bool>(tokens[static_cast<std::size_t>(i)]))
        {
            expected.push_back(i);
        }
    }
    bus.emit<ping>(0);
    CHECK(calls == expected);

    // Listeners added afterwards reuse the freed slots and still fire after every older one.
    calls.clear();
    const core::subscription late_first = bus.subscribe<ping>([&](const ping&) { calls.push_back(100); });
    const core::subscription late_second = bus.subscribe<ping>([&](const ping&) { calls.push_back(101); });
    expected.push_back(100);
    expected.push_back(101);
    bus.emit<ping>(0);
    CHECK(calls == expected);
}

TEST_CASE("event_bus: an id whose slot was reused unsubscribes nothing")
{
    core::event_bus bus;
    int first_calls = 0;
    int second_calls = 0;
    core::subscription first = bus.subscribe<ping>([&](const ping&) { ++first_calls; });
    const std::uint64_t stale = first.id();
    first.reset();

    const core::subscription second = bus.subscribe<ping>([&](const ping&) { ++second_calls; });
    CHECK(second.id() != stale);
    bus.unsubscribe(stale);
    bus.unsubscribe(0);

    bus.emit<ping>(0);
    CHECK(first_calls == 0);
    CHECK(second_calls == 1);
}

TEST_CASE("event_bus: removing many listeners one at a time leaves none behind")
{
    constexpr int k_listener_count = 10000;
    core::event_bus bus;
    int calls = 0;
    std::vector<core::subscription> tokens;
    tokens.reserve(k_listener_count);
    for (int i = 0; i < k_listener_count; ++i)
    {
        tokens.push_back(bus.subscribe<ping>([&](const ping&) { ++calls; }));
    }
    bus.emit<ping>(0);
    CHECK(calls == k_listener_count);

    // Front to back, the order a scene tears its behaviours down in.
    for (core::subscription& token : tokens)
    {
        token.reset();
    }
    calls = 0;
    bus.emit<ping>(0);
    CHECK(calls == 0);
}

TEST_CASE("event_bus: queued events of several types keep their payloads and their order")
{
    struct message
    {
        std::string text;
        std::vector<int> values;
    };

    core::event_bus bus;
    std::vector<std::string> calls;
    const core::subscription on_ping =
        bus.subscribe<ping>([&](const ping& e) { calls.push_back("ping:" + std::to_string(e.value)); });
    const core::subscription on_message = bus.subscribe<message>(
        [&](const message& e) { calls.push_back(e.text + ":" + std::to_string(e.values.size())); });

    bus.enqueue<message>(std::string(100, 'a'), std::vector<int>{1, 2, 3});
    bus.enqueue<ping>(1);
    bus.enqueue<message>("short", std::vector<int>{});
    bus.enqueue<ping>(2);
    bus.flush();

    CHECK(calls == std::vector<std::string>{std::string(100, 'a') + ":3", "ping:1", "short:0", "ping:2"});
}

TEST_CASE("event_bus: a flush called from a listener during a flush does nothing")
{
    core::event_bus bus;
    std::vector<int> seen;
    const core::subscription on_ping = bus.subscribe<ping>(
        [&](const ping& e)
        {
            seen.push_back(e.value);
            bus.flush();
        });

    bus.enqueue<ping>(1);
    bus.enqueue<ping>(2);
    bus.flush();
    CHECK(seen == std::vector<int>{1, 2});
}

TEST_CASE("event_bus: an event type first used inside a flush is queued for the next one")
{
    core::event_bus bus;
    std::vector<std::string> calls;
    core::subscription on_pong;
    const core::subscription on_ping = bus.subscribe<ping>(
        [&](const ping&)
        {
            calls.push_back("ping");
            if (!on_pong)
            {
                on_pong = bus.subscribe<pong>([&](const pong&) { calls.push_back("pong"); });
            }
            bus.enqueue<pong>(0);
        });

    bus.enqueue<ping>(0);
    bus.flush();
    CHECK(calls == std::vector<std::string>{"ping"});
    bus.flush();
    CHECK(calls == std::vector<std::string>{"ping", "pong"});
}
