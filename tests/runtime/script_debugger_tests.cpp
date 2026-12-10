// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <thread>
#include <variant>
#include <vector>

#include <nlohmann/json.hpp>

#include <alpha/config.hpp>
#include <core/os/tcp_socket.hpp>
#include <runtime/components/behavior_component.hpp>
#include <runtime/engine.hpp>
#include <runtime/engine_settings.hpp>
#include <runtime/node.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_manager.hpp>
#include <runtime/scripting/debug_protocol.hpp>
#include <runtime/scripting/lua_behavior.hpp>
#include <runtime/scripting/script_host.hpp>
#include <tests/support/test_support.hpp>

// The script debugger: the Debug Adapter Protocol's framing, and a whole session over the loopback interface, with
// the client on a thread of its own, since a stop holds the main thread until the client resumes it.

using json = nlohmann::json;

TEST_CASE("script debugger: messages are cut out of a stream however it arrives")
{
    runtime::scripting::dap::message_reader reader;
    const std::string first = runtime::scripting::dap::frame({{"seq", 1}, {"type", "request"}});
    const std::string second = runtime::scripting::dap::frame({{"seq", 2}, {"text", "caf\xC3\xA9"}});
    const std::string stream = first + "content-length: 3\r\n\r\n[1]" + "X-Other: 1\r\n\r\n" + second;

    std::vector<json> read;
    std::string error;
    for (const char byte : stream)
    {
        reader.feed(std::string_view{&byte, 1});
        while (std::optional<json> message = reader.next(&error))
        {
            read.push_back(*message);
        }
    }
    REQUIRE(read.size() == 2);
    CHECK(read[0]["seq"] == 1);
    CHECK(read[1]["text"] == "caf\xC3\xA9");
    CHECK_FALSE(error.empty());
    CHECK(reader.pending() == 0);
}

#if defined(ALPHAENGINE_TOOLS)

namespace
{
    // A port nothing listens on right now.
    std::uint16_t free_port()
    {
        core::os::tcp_listener probe;
        REQUIRE(probe.listen(0));
        return probe.port();
    }

    // The client side of a session: sends requests and reads what comes back, each wait bounded.
    struct dap_client
    {
        core::os::tcp_connection connection;
        runtime::scripting::dap::message_reader reader;
        int seq{1};

        bool connect(std::uint16_t port)
        {
            for (int attempt = 0; attempt < 200 && !connection.is_open(); ++attempt)
            {
                connection = core::os::tcp_connect("127.0.0.1", port);
                if (!connection.is_open())
                {
                    std::this_thread::sleep_for(std::chrono::milliseconds{10});
                }
            }
            return connection.is_open();
        }

        int request(const std::string& command, json arguments = json::object())
        {
            const int id = seq++;
            connection.send(runtime::scripting::dap::frame(
                {{"seq", id}, {"type", "request"}, {"command", command}, {"arguments", std::move(arguments)}}));
            return id;
        }

        // The next message @p wanted accepts, skipping the others; nullopt after ten seconds.
        template<typename Wanted>
        std::optional<json> wait_for(Wanted wanted)
        {
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{10};
            while (std::chrono::steady_clock::now() < deadline)
            {
                while (std::optional<json> message = reader.next())
                {
                    if (wanted(*message))
                    {
                        return message;
                    }
                }
                std::string bytes;
                if (!connection.receive(bytes, 50))
                {
                    return std::nullopt;
                }
                reader.feed(bytes);
            }
            return std::nullopt;
        }

        std::optional<json> response(int id)
        {
            return wait_for(
                [id](const json& message)
                { return message.value("type", "") == "response" && message.value("request_seq", 0) == id; });
        }

        std::optional<json> event(const std::string& name)
        {
            return wait_for([&name](const json& message)
                            { return message.value("type", "") == "event" && message.value("event", "") == name; });
        }

        // The body of the response to @p command, or an empty object when it failed or never came.
        json call(const std::string& command, json arguments = json::object())
        {
            const std::optional<json> answer = response(request(command, std::move(arguments)));
            return answer.has_value() && answer->value("success", false) ? answer->value("body", json::object())
                                                                         : json::object();
        }
    };

    // What the client saw, read by the test once the session is over.
    struct session_log
    {
        bool connected{false};
        bool initialized{false};
        std::string stop_reason;
        int stop_line{0};
        std::string stop_source;
        std::vector<std::string> locals;
        std::string step_value;
        std::string evaluated;
        std::string step_reason;
        int step_line{0};
        bool continued{false};
    };

    // Runs a session: a breakpoint on @p line of @p script, then a look around, a step and a continue.
    void run_client(std::uint16_t port, std::string script, int line, session_log& log)
    {
        dap_client client;
        log.connected = client.connect(port);
        if (!log.connected)
        {
            return;
        }
        client.call("initialize", {{"adapterID", "alphaengine"}});
        log.initialized = client.event("initialized").has_value();
        client.call("setBreakpoints",
                    {{"source", {{"path", script}}}, {"breakpoints", json::array({{{"line", line}}})}});
        client.call("configurationDone");

        const std::optional<json> stopped = client.event("stopped");
        if (!stopped.has_value())
        {
            return;
        }
        log.stop_reason = (*stopped)["body"].value("reason", "");
        json trace = client.call("stackTrace", {{"threadId", 1}});
        if (!trace["stackFrames"].empty())
        {
            log.stop_line = trace["stackFrames"][0].value("line", 0);
            log.stop_source = trace["stackFrames"][0]["source"].value("path", "");
        }
        const json scopes = client.call("scopes", {{"frameId", 1}});
        if (!scopes["scopes"].empty())
        {
            const json variables =
                client.call("variables", {{"variablesReference", scopes["scopes"][0]["variablesReference"]}});
            for (const json& variable : variables["variables"])
            {
                log.locals.push_back(variable.value("name", ""));
                if (variable.value("name", "") == "step")
                {
                    log.step_value = variable.value("value", "");
                }
            }
        }
        log.evaluated =
            client.call("evaluate", {{"expression", "self.count + step"}, {"frameId", 1}}).value("result", "");

        client.request("next", {{"threadId", 1}});
        if (const std::optional<json> stepped = client.event("stopped"))
        {
            log.step_reason = (*stepped)["body"].value("reason", "");
            trace = client.call("stackTrace", {{"threadId", 1}});
            if (!trace["stackFrames"].empty())
            {
                log.step_line = trace["stackFrames"][0].value("line", 0);
            }
        }
        log.continued = client.call("continue", {{"threadId", 1}}).value("allThreadsContinued", false);
        // Not waited for: the engine reads it at its next poll, which this test does not run.
        client.request("disconnect");
    }
} // namespace

TEST_CASE("script debugger: a client stops at a breakpoint, inspects the frame, steps and continues" *
          doctest::skip(!alpha::config::threads))
{
    const std::uint16_t port = free_port();
    runtime::engine_settings settings;
    settings.scripting.debugger_port = port;
    runtime::engine engine{settings};
    engine.scripts->init(engine.services());
    engine.scenes->init();
    tests::temporary_directory directory;
    const std::string script = directory
                                   .write_file("probe.lua", R"(local probe = { properties = { count = 0, after = 0 } }
function probe:on_update(dt)
    local step = 2
    self.count = self.count + step
    self.after = self.count * 10
end
return probe
)")
                                   .string();

    CHECK(engine.scripts->debugger_port() == port);
    session_log log;
    std::thread client{run_client, port, script, 4, std::ref(log)};
    for (int frame = 0; frame < 500 && !engine.scripts->debugger_attached(); ++frame)
    {
        engine.systems->run_frame();
        std::this_thread::sleep_for(std::chrono::milliseconds{2});
    }
    const bool attached = engine.scripts->debugger_attached();
    runtime::lua_behavior* probe = nullptr;
    if (attached)
    {
        runtime::node& owner = engine.scenes->persistent_scene().create_node(core::string_id{"probe"});
        probe = runtime::add_behavior<runtime::lua_behavior>(owner, *engine.scripts, script);
        // Stops at the breakpoint, and holds this thread until the client continues.
        engine.scenes->update();
    }
    client.join();

    REQUIRE(attached);
    CHECK(log.connected);
    CHECK(log.initialized);
    CHECK(log.stop_reason == "breakpoint");
    CHECK(log.stop_line == 4);
    CHECK(log.stop_source.find("probe.lua") != std::string::npos);
    CHECK(std::find(log.locals.begin(), log.locals.end(), "self") != log.locals.end());
    CHECK(std::find(log.locals.begin(), log.locals.end(), "dt") != log.locals.end());
    CHECK(log.step_value == "2");
    CHECK(log.evaluated == "2");
    CHECK(log.step_reason == "step");
    CHECK(log.step_line == 5);
    CHECK(log.continued);
    REQUIRE(probe != nullptr);
    CHECK_FALSE(probe->has_failed());
    const std::optional<runtime::field_value> after = probe->property("after");
    REQUIRE(after.has_value());
    CHECK(std::get<float>(*after) == doctest::Approx(20.0f));

    engine.scenes->quit();
    engine.scripts->quit();
}

namespace
{
    // What the client saw of a stop on an error.
    struct error_log
    {
        std::string reason;
        std::string text;
        int line{0};
        bool continued{false};
    };

    // Attaches with the default exception filter (stop on script errors), waits for the stop and continues.
    void run_error_client(std::uint16_t port, error_log& log)
    {
        dap_client client;
        if (!client.connect(port))
        {
            return;
        }
        client.call("initialize", {{"adapterID", "alphaengine"}});
        client.call("setExceptionBreakpoints", {{"filters", json::array({"errors"})}});
        client.call("configurationDone");
        const std::optional<json> stopped = client.event("stopped");
        if (!stopped.has_value())
        {
            return;
        }
        log.reason = (*stopped)["body"].value("reason", "");
        log.text = (*stopped)["body"].value("text", "");
        const json trace = client.call("stackTrace", {{"threadId", 1}});
        if (!trace["stackFrames"].empty())
        {
            log.line = trace["stackFrames"][0].value("line", 0);
        }
        log.continued = client.call("continue", {{"threadId", 1}}).value("allThreadsContinued", false);
        client.request("disconnect");
    }
} // namespace

TEST_CASE("script debugger: a script error stops where it was raised, and continuing lets it stop the behaviour" *
          doctest::skip(!alpha::config::threads))
{
    const std::uint16_t port = free_port();
    runtime::engine_settings settings;
    settings.scripting.debugger_port = port;
    runtime::engine engine{settings};
    engine.scripts->init(engine.services());
    engine.scenes->init();
    tests::temporary_directory directory;
    const std::string script = directory
                                   .write_file("faulty.lua", R"(local faulty = {}
function faulty:on_update(dt)
    local missing = nil
    return missing.field
end
return faulty
)")
                                   .string();

    error_log log;
    std::thread client{run_error_client, port, std::ref(log)};
    for (int frame = 0; frame < 500 && !engine.scripts->debugger_attached(); ++frame)
    {
        engine.systems->run_frame();
        std::this_thread::sleep_for(std::chrono::milliseconds{2});
    }
    const bool attached = engine.scripts->debugger_attached();
    runtime::lua_behavior* faulty = nullptr;
    if (attached)
    {
        runtime::node& owner = engine.scenes->persistent_scene().create_node(core::string_id{"faulty"});
        faulty = runtime::add_behavior<runtime::lua_behavior>(owner, *engine.scripts, script);
        engine.scenes->update();
    }
    client.join();

    REQUIRE(attached);
    CHECK(log.reason == "exception");
    CHECK(log.text.find("faulty.lua:4:") != std::string::npos);
    CHECK(log.line == 4);
    CHECK(log.continued);
    REQUIRE(faulty != nullptr);
    CHECK(faulty->has_failed());

    engine.scenes->quit();
    engine.scripts->quit();
}

#endif
