// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <core/time.hpp>
#include <runtime/tool.hpp>

namespace
{
    // A tool that records each call it gets, tagged with its name, and
    // captures the input classes it is told to.
    struct recording_tool final : runtime::tool
    {
        recording_tool(std::string tool_name, std::vector<std::string>& calls, platform::input_capture capture = {})
            : name{std::move(tool_name)}, log{&calls}, captured{capture}
        {
        }

        void init(runtime::tool_context& context) override
        {
            static_cast<void>(context);
            log->push_back(name + ".init");
        }

        platform::input_capture handle_event(const void* native_event) override
        {
            log->push_back(name + (native_event != nullptr ? ".event" : ".null_event"));
            return captured;
        }

        void begin_frame() override
        {
            log->push_back(name + ".begin");
        }

        void end_frame() override
        {
            log->push_back(name + ".end");
        }

        void shutdown() override
        {
            log->push_back(name + ".shutdown");
        }

        std::string name;
        std::vector<std::string>* log;
        platform::input_capture captured;
    };

    // A tool that records its destruction.
    struct destroyed_tool final : runtime::tool
    {
        destroyed_tool(std::string tool_name, std::vector<std::string>& calls) : name{std::move(tool_name)}, log{&calls}
        {
        }

        ~destroyed_tool() override
        {
            log->push_back(name + ".destroyed");
        }

        destroyed_tool(const destroyed_tool&) = delete;
        destroyed_tool& operator=(const destroyed_tool&) = delete;
        destroyed_tool(destroyed_tool&&) = delete;
        destroyed_tool& operator=(destroyed_tool&&) = delete;

        void init(runtime::tool_context& context) override
        {
            static_cast<void>(context);
        }

        void shutdown() override {}

        std::string name;
        std::vector<std::string>* log;
    };

    // A tool that writes only the hooks it must.
    struct minimal_tool final : runtime::tool
    {
        void init(runtime::tool_context& context) override
        {
            static_cast<void>(context);
        }

        void shutdown() override {}
    };
} // namespace

TEST_CASE("tool_host: frame hooks run in the order the tools were added, shutdown in reverse")
{
    std::vector<std::string> calls;
    runtime::tool_host host;
    CHECK(host.empty());
    host.add(std::make_unique<recording_tool>("a", calls));
    host.add(nullptr);
    host.add(std::make_unique<recording_tool>("b", calls));
    CHECK_FALSE(host.empty());

    host.begin_frame();
    host.end_frame();
    host.shutdown();
    CHECK(calls == std::vector<std::string>{"a.begin", "b.begin", "a.end", "b.end", "b.shutdown", "a.shutdown"});

    host.clear();
    CHECK(host.empty());
}

TEST_CASE("tool_host: the tools are destroyed in reverse order")
{
    std::vector<std::string> calls;
    {
        runtime::tool_host host;
        host.add(std::make_unique<destroyed_tool>("a", calls));
        host.add(std::make_unique<destroyed_tool>("b", calls));
    }
    CHECK(calls == std::vector<std::string>{"b.destroyed", "a.destroyed"});
}

TEST_CASE("tool_host: every tool sees every event, and the game loses what any of them captures")
{
    std::vector<std::string> calls;
    runtime::tool_host host;
    host.add(std::make_unique<recording_tool>("a", calls, platform::input_capture{.keyboard = true, .mouse = false}));
    host.add(std::make_unique<recording_tool>("b", calls, platform::input_capture{.keyboard = false, .mouse = true}));

    const int event = 0;
    const platform::input_capture captured = host.handle_event(&event);
    CHECK(captured.keyboard);
    CHECK(captured.mouse);
    CHECK(calls == std::vector<std::string>{"a.event", "b.event"});
}

TEST_CASE("tool_host: with no tool capturing, the game keeps its input")
{
    runtime::tool_host host;
    host.add(std::make_unique<minimal_tool>());
    const int event = 0;
    const platform::input_capture captured = host.handle_event(&event);
    CHECK_FALSE(captured.keyboard);
    CHECK_FALSE(captured.mouse);
    // The default hooks do nothing.
    host.begin_frame();
    host.end_frame();
    host.shutdown();
}

TEST_CASE("play_state: play, pause and edit drive the clock")
{
    core::time clock;
    runtime::play_state play{clock};
    CHECK(play.mode() == runtime::play_mode::play);

    play.set_mode(runtime::play_mode::edit);
    CHECK(play.mode() == runtime::play_mode::edit);
    CHECK(clock.is_paused());

    play.set_mode(runtime::play_mode::play);
    CHECK(play.mode() == runtime::play_mode::play);
    CHECK_FALSE(clock.is_paused());

    play.set_mode(runtime::play_mode::pause);
    CHECK(play.mode() == runtime::play_mode::pause);
    CHECK(clock.is_paused());

    // The clock's own pause reads as pause, outside edit mode.
    play.set_mode(runtime::play_mode::play);
    clock.set_paused(true);
    CHECK(play.mode() == runtime::play_mode::pause);

    // Edit mode holds whatever the clock says.
    play.set_mode(runtime::play_mode::edit);
    clock.set_paused(false);
    CHECK(play.mode() == runtime::play_mode::edit);
}

TEST_CASE("play_mode_name names each mode")
{
    CHECK(std::string{runtime::play_mode_name(runtime::play_mode::play)} == "play");
    CHECK(std::string{runtime::play_mode_name(runtime::play_mode::pause)} == "pause");
    CHECK(std::string{runtime::play_mode_name(runtime::play_mode::edit)} == "edit");
}
