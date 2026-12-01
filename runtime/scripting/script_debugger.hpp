// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file script_debugger.hpp
 * @brief The script debugger: breakpoints, stepping and inspection of the
 *        scripts through the Debug Adapter Protocol, so an editor can
 *        attach to a running engine.
 *
 * Private to the scripting implementation, like lua_state.hpp: it names
 * Lua's C API. The host makes one in tools builds when
 * @c scripting_settings::debugger_port is set (see
 * runtime/scripting/script_host.hpp for how to attach).
 *
 * **How it stops.** The host's debug hook hands it every line a script runs
 * while it wants line events — while a breakpoint is set, a step is under
 * way or a pause was asked for — and the host's message handler hands it
 * every script error. When it stops, it serves the client from inside that
 * call, on the main thread, until the client resumes: the whole engine
 * waits, its window included, as a native debugger stopping the process
 * would. While running, the client is served once a frame (@ref poll).
 *
 * **What it shows.** One thread, the Lua state. Each stop lists the stack's
 * Lua frames (the C functions above the innermost Lua frame left out),
 * each with its locals and upvalues, tables expandable; a value is shown as
 * @c tostring shows it. An expression evaluated in a frame (a watch, a
 * hover, the debug console) runs as Lua with the frame's locals and
 * upvalues in scope, over the frame's environment; an assignment it makes
 * goes to a scratch table, not to the variable. Errors are reported with
 * the stack they were raised in when the client asks to stop on them (the
 * @c "errors" exception filter, on by default).
 *
 * **Limits.** A coroutine created before the line events were turned on
 * does not report its lines; breakpoints in it are not hit until it is
 * created again. A breakpoint is checked by file and line only: a line
 * with no code never stops.
 */

#pragma once

extern "C"
{
#include <lua.h>
}

#include <cstdint>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

#include <nlohmann/json.hpp>

#include <core/os/tcp_socket.hpp>
#include <runtime/scripting/debug_protocol.hpp>

namespace runtime::scripting
{
    struct script_budget;

    /**
     * @brief Installs the host's debug hook on @p main with the events
     *        @p budget asks for: the instruction count when it has a limit,
     *        and every line while its debugger wants them. Defined by the
     *        host (script_host.cpp).
     */
    void install_hook(lua_State* main, const script_budget& budget);

    /** @brief A Debug Adapter Protocol server over the host's Lua state; see the file notes. */
    class script_debugger
    {
    public:
        /** @brief A debugger of the state @p main, whose hook follows @p budget; it listens nowhere yet. */
        script_debugger(lua_State* main, script_budget& budget);
        ~script_debugger();

        script_debugger(const script_debugger&) = delete;
        script_debugger& operator=(const script_debugger&) = delete;
        script_debugger(script_debugger&&) = delete;
        script_debugger& operator=(script_debugger&&) = delete;

        /** @brief Listens for a client on @p port of the loopback interface; false, with @p error set, when it cannot.
         */
        bool listen(std::uint16_t port, std::string* error);

        /** @brief The port it listens on; 0 when it does not. */
        std::uint16_t port() const noexcept
        {
            return m_listener.port();
        }

        /** @brief Whether a client is connected and has finished configuring (sent @c configurationDone). */
        bool attached() const noexcept
        {
            return m_client.is_open() && m_configured;
        }

        /**
         * @brief Accepts a client when none is connected and serves the
         *        requests that have arrived, waiting at most @p timeout_ms
         *        milliseconds for the first; run once a frame.
         */
        void poll(int timeout_ms);

        /** @brief Serves clients until one has attached; for a run that must stop at its first lines. */
        void wait_for_client();

        /** @brief Whether the host's hook must report every line: a breakpoint is set, or a step or pause is due. */
        bool wants_line_events() const noexcept;

        /** @brief A line event from the host's hook, on the thread @p state; may stop there. */
        void on_line(lua_State* state, lua_Debug* event);

        /**
         * @brief A script error, from the host's message handler, before the
         *        stack unwinds; may stop there. @p message is the error's
         *        text.
         */
        void on_error(lua_State* state, const char* message);

    private:
        enum class run_mode
        {
            running,
            pause_requested,
            step_in,
            step_over,
            step_out,
        };

        // One frame of a stop: its stack level on the stopped thread and what the client is shown.
        struct frame_info
        {
            int level{0};
            std::string name;
            std::string source;
            int line{0};
        };

        // What a variables reference expands: a frame's locals or upvalues, or a table kept in the registry.
        struct container
        {
            enum class kind
            {
                locals,
                upvalues,
                table,
            };
            kind what{kind::table};
            int level{0};
            int ref{0};
        };

        void send(const nlohmann::json& message);
        void respond(const nlohmann::json& request,
                     bool success,
                     nlohmann::json body = nullptr,
                     const std::string& message = {});
        void send_event(const char* name, nlohmann::json body = nullptr);

        // Reads what has arrived, waiting at most @p timeout_ms, and handles each whole message.
        void serve(int timeout_ms);
        void handle(const nlohmann::json& request);
        void handle_set_breakpoints(const nlohmann::json& request);
        void handle_stack_trace(const nlohmann::json& request);
        void handle_scopes(const nlohmann::json& request);
        void handle_variables(const nlohmann::json& request);
        void handle_evaluate(const nlohmann::json& request);
        void resume(run_mode mode);
        void on_disconnect();

        // Stops on @p state for @p reason, serving the client until it resumes.
        void stop(lua_State* state, const char* reason, const std::string& text);

        // The key a source is matched by: the VFS's canonical key of the file a chunk name or a client path names.
        const std::string& source_key(const std::string& source);
        bool has_breakpoint(const char* source, int line);

        // A variable for the value on top of the stopped thread's stack, popping it.
        nlohmann::json pop_variable(const std::string& name);
        int expand(container entry);
        void release_stop();

        lua_State* m_main;
        script_budget& m_budget;
        core::os::tcp_listener m_listener;
        core::os::tcp_connection m_client;
        dap::message_reader m_reader;
        std::int64_t m_seq{1};
        bool m_configured{false};
        bool m_stop_on_errors{true};

        // The lines with a breakpoint, by source key, and every such line, to rule a line out cheaply.
        std::unordered_map<std::string, std::set<int>> m_breakpoints;
        std::set<int> m_breakpoint_lines;
        std::unordered_map<std::string, std::string> m_source_keys;

        run_mode m_mode{run_mode::running};
        lua_State* m_step_thread{nullptr};
        int m_step_depth{0};

        // The stop being served, if any.
        bool m_stopped{false};
        lua_State* m_thread{nullptr};
        std::vector<frame_info> m_frames;
        std::vector<container> m_containers;
    };
} // namespace runtime::scripting
