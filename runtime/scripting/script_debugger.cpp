// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#define LOG_CATEGORY "script"

#include <runtime/scripting/script_debugger.hpp>

#include <runtime/scripting/lua_state.hpp>

#include <cstdio>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

#include <core/log.hpp>
#include <core/os/os.hpp>
#include <core/vfs/vfs.hpp>

// Everything here runs inside a hook or a message handler, with C++ frames between Lua and the
// interpreter, and Lua is built as C: an error raised through these frames would skip their destructors.
// So only calls that cannot raise are made on the stopped thread, except inside lua_pcall, and the
// scripts' memory limit is lifted while a stop is served, so an allocation cannot fail on it.

namespace
{
    using json = nlohmann::json;

    // The one thread the client is shown: the Lua state.
    constexpr int k_thread_id = 1;
    // How long the stop loop waits for a message before looking again, in milliseconds.
    constexpr int k_stop_poll_ms = 50;
    // The most entries of one table listed, so a huge table cannot stall the editor.
    constexpr int k_max_entries = 1000;
    // The longest string shown before it is cut.
    constexpr std::size_t k_max_string = 512;

    // luaL_tolstring as a function, for lua_pcall: a __tostring or __name that raises is caught.
    int to_display(lua_State* state)
    {
        luaL_tolstring(state, 1, nullptr);
        return 1;
    }

    std::string quote(const char* text, std::size_t length)
    {
        std::string quoted = "\"";
        const std::size_t shown = length > k_max_string ? k_max_string : length;
        for (std::size_t index = 0; index < shown; ++index)
        {
            const char c = text[index];
            switch (c)
            {
            case '"':
                quoted += "\\\"";
                break;
            case '\\':
                quoted += "\\\\";
                break;
            case '\n':
                quoted += "\\n";
                break;
            case '\r':
                quoted += "\\r";
                break;
            case '\t':
                quoted += "\\t";
                break;
            default:
                quoted += c;
            }
        }
        quoted += shown < length ? "\"..." : "\"";
        return quoted;
    }

    std::string format_number(lua_State* state, int index)
    {
        char text[64];
        if (lua_isinteger(state, index) != 0)
        {
            std::snprintf(text, sizeof(text), "%lld", static_cast<long long>(lua_tointeger(state, index)));
        }
        else
        {
            std::snprintf(text, sizeof(text), "%.14g", static_cast<double>(lua_tonumber(state, index)));
        }
        return text;
    }

    // The value at @p index as the client is shown it; never converts the value in place.
    std::string describe(lua_State* state, int index)
    {
        index = lua_absindex(state, index);
        switch (lua_type(state, index))
        {
        case LUA_TNIL:
            return "nil";
        case LUA_TBOOLEAN:
            return lua_toboolean(state, index) != 0 ? "true" : "false";
        case LUA_TNUMBER:
            return format_number(state, index);
        case LUA_TSTRING:
        {
            std::size_t length = 0;
            const char* text = lua_tolstring(state, index, &length);
            return quote(text, length);
        }
        default:
            break;
        }
        if (lua_checkstack(state, 2) == 0)
        {
            return luaL_typename(state, index);
        }
        lua_pushcfunction(state, &to_display);
        lua_pushvalue(state, index);
        if (lua_pcall(state, 1, 1, 0) != LUA_OK)
        {
            lua_pop(state, 1);
            return luaL_typename(state, index);
        }
        std::size_t length = 0;
        const char* text = lua_tolstring(state, -1, &length);
        std::string shown = text != nullptr ? std::string{text, length > k_max_string ? k_max_string : length}
                                            : std::string{luaL_typename(state, index)};
        lua_pop(state, 1);
        return shown;
    }

    // A table key as a variable's name: a string as it is, anything else in brackets.
    std::string key_name(lua_State* state, int index)
    {
        if (lua_type(state, index) == LUA_TSTRING)
        {
            std::size_t length = 0;
            const char* text = lua_tolstring(state, index, &length);
            return std::string{text, length};
        }
        return "[" + describe(state, index) + "]";
    }

    // The number of frames on @p state's stack.
    int stack_depth(lua_State* state)
    {
        lua_Debug frame{};
        int depth = 0;
        while (lua_getstack(state, depth, &frame) != 0)
        {
            ++depth;
        }
        return depth;
    }

    std::string normalised(const std::string& path)
    {
        const std::u8string text = core::os::utf8_path(path).lexically_normal().generic_u8string();
        return std::string(text.begin(), text.end());
    }

    // Lifts the scripts' memory limit (and instruction count) for a scope, restoring it after.
    class unarmed
    {
    public:
        explicit unarmed(runtime::scripting::script_budget& budget) noexcept : m_budget{budget}, m_armed{budget.armed}
        {
            m_budget.armed = false;
        }
        ~unarmed()
        {
            m_budget.armed = m_armed;
        }
        unarmed(const unarmed&) = delete;
        unarmed& operator=(const unarmed&) = delete;
        unarmed(unarmed&&) = delete;
        unarmed& operator=(unarmed&&) = delete;

    private:
        runtime::scripting::script_budget& m_budget;
        bool m_armed;
    };
} // namespace

namespace runtime::scripting
{
    script_debugger::script_debugger(lua_State* main, script_budget& budget) : m_main{main}, m_budget{budget} {}

    script_debugger::~script_debugger()
    {
        if (m_client.is_open())
        {
            send_event("terminated");
        }
    }

    bool script_debugger::listen(std::uint16_t port, std::string* error)
    {
        return m_listener.listen(port, error);
    }

    void script_debugger::poll(int timeout_ms)
    {
        if (!m_client.is_open())
        {
            std::optional<core::os::tcp_connection> client = m_listener.accept(timeout_ms);
            if (!client.has_value())
            {
                return;
            }
            m_client = std::move(*client);
            m_reader = dap::message_reader{};
            m_seq = 1;
            m_configured = false;
            LOG_INF("Script debugger: a client connected");
            timeout_ms = 0;
        }
        serve(timeout_ms);
    }

    void script_debugger::wait_for_client()
    {
        LOG_INF("Script debugger: waiting on port %u for a client to attach", static_cast<unsigned>(port()));
        while (!attached() && m_listener.is_listening())
        {
            poll(k_stop_poll_ms);
        }
    }

    bool script_debugger::wants_line_events() const noexcept
    {
        return m_client.is_open() && (!m_breakpoint_lines.empty() || m_mode != run_mode::running);
    }

    void script_debugger::send(const json& message)
    {
        if (m_client.is_open() && !m_client.send(dap::frame(message)))
        {
            LOG_WRN("Script debugger: the client went away");
        }
    }

    void script_debugger::respond(const json& request, bool success, json body, const std::string& message)
    {
        json response = {
            {"seq", m_seq++},
            {"type", "response"},
            {"request_seq", request.value("seq", 0)},
            {"success", success},
            {"command", request.value("command", std::string{})},
        };
        if (!body.is_null())
        {
            response["body"] = std::move(body);
        }
        if (!success)
        {
            response["message"] = message;
        }
        send(response);
    }

    void script_debugger::send_event(const char* name, json body)
    {
        json event = {{"seq", m_seq++}, {"type", "event"}, {"event", name}};
        if (!body.is_null())
        {
            event["body"] = std::move(body);
        }
        send(event);
    }

    void script_debugger::serve(int timeout_ms)
    {
        std::string bytes;
        if (!m_client.receive(bytes, timeout_ms))
        {
            on_disconnect();
            return;
        }
        m_reader.feed(bytes);
        std::string error;
        while (std::optional<json> message = m_reader.next(&error))
        {
            if (message->value("type", std::string{}) == "request")
            {
                handle(*message);
            }
            if (!m_client.is_open())
            {
                on_disconnect();
                return;
            }
        }
        if (!error.empty())
        {
            LOG_WRN("Script debugger: %s; skipped", error.c_str());
        }
    }

    void script_debugger::handle(const json& request)
    {
        const std::string command = request.value("command", std::string{});
        if (command == "initialize")
        {
            respond(request,
                    true,
                    {
                        {"supportsConfigurationDoneRequest", true},
                        {"supportsEvaluateForHovers", true},
                        {"exceptionBreakpointFilters",
                         json::array({{{"filter", "errors"}, {"label", "Script errors"}, {"default", true}}})},
                    });
            send_event("initialized");
        }
        else if (command == "launch" || command == "attach")
        {
            respond(request, true);
        }
        else if (command == "setBreakpoints")
        {
            handle_set_breakpoints(request);
        }
        else if (command == "setExceptionBreakpoints")
        {
            m_stop_on_errors = false;
            const json filters = request.value("arguments", json::object()).value("filters", json::array());
            for (const json& filter : filters)
            {
                if (filter.is_string() && filter.get<std::string>() == "errors")
                {
                    m_stop_on_errors = true;
                }
            }
            respond(request, true);
        }
        else if (command == "configurationDone")
        {
            m_configured = true;
            respond(request, true);
        }
        else if (command == "threads")
        {
            respond(request, true, {{"threads", json::array({{{"id", k_thread_id}, {"name", "Lua"}}})}});
        }
        else if (command == "pause")
        {
            respond(request, true);
            if (!m_stopped)
            {
                m_mode = run_mode::pause_requested;
                install_hook(m_main, m_budget);
            }
        }
        else if (command == "continue")
        {
            respond(request, true, {{"allThreadsContinued", true}});
            resume(run_mode::running);
        }
        else if (command == "next" || command == "stepIn" || command == "stepOut")
        {
            respond(request, true);
            resume(command == "next" ? run_mode::step_over
                                     : (command == "stepIn" ? run_mode::step_in : run_mode::step_out));
        }
        else if (command == "stackTrace")
        {
            handle_stack_trace(request);
        }
        else if (command == "scopes")
        {
            handle_scopes(request);
        }
        else if (command == "variables")
        {
            handle_variables(request);
        }
        else if (command == "evaluate")
        {
            handle_evaluate(request);
        }
        else if (command == "disconnect")
        {
            respond(request, true);
            m_client.close();
        }
        else
        {
            respond(request, false, nullptr, "the script debugger does not support '" + command + "'");
        }
    }

    const std::string& script_debugger::source_key(const std::string& source)
    {
        const auto found = m_source_keys.find(source);
        if (found != m_source_keys.end())
        {
            return found->second;
        }
        return m_source_keys.emplace(source, core::default_vfs().canonical_key(core::os::utf8_path(normalised(source))))
            .first->second;
    }

    void script_debugger::handle_set_breakpoints(const json& request)
    {
        const json arguments = request.value("arguments", json::object());
        const std::string path = arguments.value("source", json::object()).value("path", std::string{});
        if (path.empty())
        {
            respond(request, false, nullptr, "a breakpoint's source has no path");
            return;
        }
        std::set<int>& lines = m_breakpoints[source_key(path)];
        lines.clear();
        json verified = json::array();
        for (const json& breakpoint : arguments.value("breakpoints", json::array()))
        {
            const int line = breakpoint.value("line", 0);
            if (line > 0)
            {
                lines.insert(line);
            }
            verified.push_back({{"verified", line > 0}, {"line", line}});
        }
        m_breakpoint_lines.clear();
        for (const auto& [key, lines_of_source] : m_breakpoints)
        {
            m_breakpoint_lines.insert(lines_of_source.begin(), lines_of_source.end());
        }
        respond(request, true, {{"breakpoints", std::move(verified)}});
        install_hook(m_main, m_budget);
    }

    bool script_debugger::has_breakpoint(const char* source, int line)
    {
        if (source == nullptr || source[0] != '@' || !m_breakpoint_lines.contains(line))
        {
            return false;
        }
        const auto found = m_breakpoints.find(source_key(source + 1));
        return found != m_breakpoints.end() && found->second.contains(line);
    }

    void script_debugger::on_line(lua_State* state, lua_Debug* event)
    {
        if (m_stopped || !m_client.is_open() || lua_getinfo(state, "Sl", event) == 0)
        {
            return;
        }
        const char* reason = nullptr;
        switch (m_mode)
        {
        case run_mode::pause_requested:
            reason = "pause";
            break;
        case run_mode::step_in:
            reason = "step";
            break;
        case run_mode::step_over:
            if (state != m_step_thread || stack_depth(state) <= m_step_depth)
            {
                reason = "step";
            }
            break;
        case run_mode::step_out:
            if (state != m_step_thread || stack_depth(state) < m_step_depth)
            {
                reason = "step";
            }
            break;
        case run_mode::running:
            break;
        }
        if (reason == nullptr && has_breakpoint(event->source, event->currentline))
        {
            reason = "breakpoint";
        }
        if (reason != nullptr)
        {
            stop(state, reason, {});
        }
    }

    void script_debugger::on_error(lua_State* state, const char* message)
    {
        if (m_stopped || !m_stop_on_errors || !attached())
        {
            return;
        }
        stop(state, "exception", message != nullptr ? message : "");
    }

    void script_debugger::stop(lua_State* state, const char* reason, const std::string& text)
    {
        const unarmed lifted{m_budget};
        m_stopped = true;
        m_thread = state;
        m_mode = run_mode::running;
        m_frames.clear();
        m_containers.clear();

        lua_Debug frame{};
        bool seen_lua = false;
        for (int level = 0; lua_getstack(state, level, &frame) != 0; ++level)
        {
            if (lua_getinfo(state, "Sln", &frame) == 0)
            {
                continue;
            }
            const bool is_c = frame.what != nullptr && frame.what[0] == 'C';
            if (is_c && !seen_lua)
            {
                continue;
            }
            seen_lua = seen_lua || !is_c;
            frame_info info;
            info.level = level;
            info.line = frame.currentline > 0 ? frame.currentline : 0;
            if (frame.name != nullptr)
            {
                info.name = frame.name;
            }
            else if (frame.what != nullptr && std::string_view{frame.what} == "main")
            {
                info.name = "main chunk";
            }
            else if (is_c)
            {
                info.name = "[C]";
            }
            else
            {
                // A hook the host calls has no name of its own; the file and line it is defined at name it.
                info.name = "function <" + std::string{frame.short_src} + ":" + std::to_string(frame.linedefined) + ">";
            }
            if (!is_c && frame.source != nullptr && frame.source[0] == '@')
            {
                info.source = frame.source + 1;
            }
            m_frames.push_back(std::move(info));
        }

        json body = {{"reason", reason}, {"threadId", k_thread_id}, {"allThreadsStopped", true}};
        if (!text.empty())
        {
            body["text"] = text;
            body["description"] = "Script error";
        }
        send_event("stopped", std::move(body));

        while (m_stopped && m_client.is_open())
        {
            serve(k_stop_poll_ms);
        }
        release_stop();
        m_stopped = false;
        m_thread = nullptr;
        install_hook(m_main, m_budget);
    }

    void script_debugger::resume(run_mode mode)
    {
        if (m_stopped && m_thread != nullptr && (mode == run_mode::step_over || mode == run_mode::step_out))
        {
            m_step_thread = m_thread;
            // The depth of the innermost Lua frame of the stop.
            const int top_level = m_frames.empty() ? 0 : m_frames.front().level;
            m_step_depth = stack_depth(m_thread) - top_level;
        }
        m_mode = mode;
        m_stopped = false;
        if (mode != run_mode::running)
        {
            install_hook(m_main, m_budget);
        }
    }

    void script_debugger::on_disconnect()
    {
        if (m_client.is_open())
        {
            m_client.close();
        }
        LOG_INF("Script debugger: the client detached");
        m_configured = false;
        m_breakpoints.clear();
        m_breakpoint_lines.clear();
        m_mode = run_mode::running;
        m_stopped = false;
        install_hook(m_main, m_budget);
    }

    void script_debugger::handle_stack_trace(const json& request)
    {
        if (!m_stopped)
        {
            respond(request, false, nullptr, "the scripts are running");
            return;
        }
        json frames = json::array();
        for (std::size_t index = 0; index < m_frames.size(); ++index)
        {
            const frame_info& info = m_frames[index];
            json entry = {{"id", static_cast<int>(index) + 1}, {"name", info.name}, {"line", info.line}, {"column", 1}};
            if (!info.source.empty())
            {
                const std::filesystem::path native = core::default_vfs().resolve(core::os::utf8_path(info.source));
                entry["source"] = {
                    {"name", core::os::path_to_utf8(core::os::utf8_path(info.source).filename())},
                    {"path", core::os::path_to_utf8(native)},
                };
            }
            else
            {
                entry["presentationHint"] = "subtle";
            }
            frames.push_back(std::move(entry));
        }
        respond(request, true, {{"stackFrames", std::move(frames)}, {"totalFrames", m_frames.size()}});
    }

    void script_debugger::handle_scopes(const json& request)
    {
        const int id = request.value("arguments", json::object()).value("frameId", 0);
        if (!m_stopped || id < 1 || id > static_cast<int>(m_frames.size()))
        {
            respond(request, false, nullptr, "there is no such frame");
            return;
        }
        const int level = m_frames[static_cast<std::size_t>(id - 1)].level;
        const int locals = expand(container{container::kind::locals, level, 0});
        const int upvalues = expand(container{container::kind::upvalues, level, 0});
        respond(request,
                true,
                {{"scopes",
                  json::array({
                      {{"name", "Locals"}, {"variablesReference", locals}, {"expensive", false}},
                      {{"name", "Upvalues"}, {"variablesReference", upvalues}, {"expensive", false}},
                  })}});
    }

    int script_debugger::expand(container entry)
    {
        m_containers.push_back(entry);
        return static_cast<int>(m_containers.size());
    }

    json script_debugger::pop_variable(const std::string& name)
    {
        lua_State* state = m_thread;
        json variable = {{"name", name}, {"value", describe(state, -1)}, {"type", luaL_typename(state, -1)}};
        if (lua_type(state, -1) == LUA_TTABLE)
        {
            variable["variablesReference"] =
                expand(container{container::kind::table, 0, luaL_ref(state, LUA_REGISTRYINDEX)});
        }
        else
        {
            variable["variablesReference"] = 0;
            lua_pop(state, 1);
        }
        return variable;
    }

    void script_debugger::handle_variables(const json& request)
    {
        const int id = request.value("arguments", json::object()).value("variablesReference", 0);
        if (!m_stopped || id < 1 || id > static_cast<int>(m_containers.size()))
        {
            respond(request, false, nullptr, "there are no such variables");
            return;
        }
        const container entry = m_containers[static_cast<std::size_t>(id - 1)];
        lua_State* state = m_thread;
        json variables = json::array();
        if (lua_checkstack(state, 8) == 0)
        {
            respond(request, false, nullptr, "the Lua stack is full");
            return;
        }
        lua_Debug frame{};
        if (entry.what == container::kind::locals && lua_getstack(state, entry.level, &frame) != 0)
        {
            for (int index = 1;; ++index)
            {
                const char* name = lua_getlocal(state, &frame, index);
                if (name == nullptr)
                {
                    break;
                }
                if (name[0] == '(')
                {
                    lua_pop(state, 1);
                    continue;
                }
                variables.push_back(pop_variable(name));
            }
        }
        else if (entry.what == container::kind::upvalues && lua_getstack(state, entry.level, &frame) != 0 &&
                 lua_getinfo(state, "f", &frame) != 0)
        {
            const int function = lua_gettop(state);
            for (int index = 1;; ++index)
            {
                const char* name = lua_getupvalue(state, function, index);
                if (name == nullptr)
                {
                    break;
                }
                variables.push_back(pop_variable(name[0] != '\0' ? name : "?"));
            }
            lua_pop(state, 1);
        }
        else if (entry.what == container::kind::table)
        {
            lua_rawgeti(state, LUA_REGISTRYINDEX, entry.ref);
            const int table = lua_gettop(state);
            lua_pushnil(state);
            int count = 0;
            while (lua_next(state, table) != 0)
            {
                if (++count > k_max_entries)
                {
                    lua_pop(state, 2);
                    variables.push_back({{"name", "..."}, {"value", "(more entries)"}, {"variablesReference", 0}});
                    break;
                }
                const std::string name = key_name(state, -2);
                variables.push_back(pop_variable(name));
            }
            lua_pop(state, 1);
        }
        respond(request, true, {{"variables", std::move(variables)}});
    }

    void script_debugger::handle_evaluate(const json& request)
    {
        const json arguments = request.value("arguments", json::object());
        const std::string expression = arguments.value("expression", std::string{});
        const int id = arguments.value("frameId", 0);
        if (!m_stopped || id < 1 || id > static_cast<int>(m_frames.size()))
        {
            respond(request, false, nullptr, "an expression is evaluated in a frame of a stop");
            return;
        }
        lua_State* state = m_thread;
        if (lua_checkstack(state, 8) == 0)
        {
            respond(request, false, nullptr, "the Lua stack is full");
            return;
        }
        const int top = lua_gettop(state);
        std::string chunk = "return " + expression;
        int status = luaL_loadbufferx(state, chunk.data(), chunk.size(), "=(evaluate)", "t");
        if (status != LUA_OK)
        {
            // Not an expression; run it as a statement.
            lua_pop(state, 1);
            status = luaL_loadbufferx(state, expression.data(), expression.size(), "=(evaluate)", "t");
        }
        if (status != LUA_OK)
        {
            const std::string message = describe(state, -1);
            lua_settop(state, top);
            respond(request, false, nullptr, message);
            return;
        }
        const int code = lua_gettop(state);

        // The scope: a table holding the frame's upvalues, then its locals (an inner name wins), over the
        // frame's environment (its _ENV upvalue, or the globals).
        lua_newtable(state);
        const int scope = lua_gettop(state);
        lua_newtable(state);
        lua_pushglobaltable(state);
        lua_Debug frame{};
        const int level = m_frames[static_cast<std::size_t>(id - 1)].level;
        if (lua_getstack(state, level, &frame) != 0 && lua_getinfo(state, "f", &frame) != 0)
        {
            const int function = lua_gettop(state);
            for (int index = 1;; ++index)
            {
                const char* name = lua_getupvalue(state, function, index);
                if (name == nullptr)
                {
                    break;
                }
                if (std::string_view{name} == "_ENV")
                {
                    // The environment replaces the globals as the scope's fallback.
                    lua_replace(state, function - 1);
                    continue;
                }
                lua_setfield(state, scope, name);
            }
            lua_pop(state, 1);
            for (int index = 1;; ++index)
            {
                const char* name = lua_getlocal(state, &frame, index);
                if (name == nullptr)
                {
                    break;
                }
                if (name[0] == '(')
                {
                    lua_pop(state, 1);
                    continue;
                }
                lua_setfield(state, scope, name);
            }
        }
        lua_setfield(state, -2, "__index");
        lua_setmetatable(state, scope);
        lua_setupvalue(state, code, 1);

        if (lua_pcall(state, 0, 1, 0) != LUA_OK)
        {
            const std::string message = describe(state, -1);
            lua_settop(state, top);
            respond(request, false, nullptr, message);
            return;
        }
        json variable = pop_variable("result");
        lua_settop(state, top);
        respond(request,
                true,
                {{"result", variable["value"]},
                 {"type", variable["type"]},
                 {"variablesReference", variable["variablesReference"]}});
    }

    void script_debugger::release_stop()
    {
        for (const container& entry : m_containers)
        {
            if (entry.what == container::kind::table)
            {
                luaL_unref(m_main, LUA_REGISTRYINDEX, entry.ref);
            }
        }
        m_containers.clear();
        m_frames.clear();
    }
} // namespace runtime::scripting
