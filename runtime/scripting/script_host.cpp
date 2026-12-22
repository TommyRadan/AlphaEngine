// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#define LOG_CATEGORY "script"

#include <runtime/scripting/lua_state.hpp>

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <optional>
#include <stdexcept>
#include <string_view>
#include <system_error>
#include <utility>

#include <alpha/config.hpp>
#include <assets/visual_script.hpp>
#include <core/log.hpp>
#include <core/math/math.hpp>
#include <core/memory_tracking.hpp>
#include <core/os/os.hpp>
#include <core/profiler.hpp>
#include <core/vfs/vfs.hpp>
#include <rendering_engine/lighting/environment_probe.hpp>
#include <rendering_engine/renderer.hpp>
#include <runtime/engine_services.hpp>
#include <runtime/engine_settings.hpp>
#include <runtime/scene_manager.hpp>

namespace
{
    namespace scripting = runtime::scripting;

#if defined(ALPHAENGINE_TOOLS)
    constexpr bool k_hot_reload = true;
#else
    constexpr bool k_hot_reload = false;
#endif

    // How often the hot-reload watchers rescan their directories, in seconds.
    constexpr double k_poll_interval = 0.5;

    // How many instructions run between two calls of the instruction-count hook.
    constexpr int k_hook_interval = 1000;

    // The state's allocator: the C heap, bounded by the budget's memory limit while a script runs, with every
    // block charged to the scripting tag of core::memory. A free or a shrink always succeeds, as Lua requires.
    void* allocate(void* user_data, void* block, std::size_t old_size, std::size_t new_size)
    {
        auto& budget = *static_cast<scripting::script_budget*>(user_data);
        // For a new block, old_size names the kind of object, not a size.
        const std::size_t held = block != nullptr ? old_size : 0;
        if (new_size == 0)
        {
            if (block != nullptr)
            {
                core::memory::record_free(core::memory::tag::scripting, held);
            }
            std::free(block);
            budget.memory_used -= held;
            return nullptr;
        }
        if (budget.armed && budget.memory_limit != 0 && new_size > held &&
            budget.memory_used - held + new_size > budget.memory_limit)
        {
            return nullptr;
        }
        void* grown = std::realloc(block, new_size);
        if (grown == nullptr)
        {
            return nullptr;
        }
        budget.memory_used = budget.memory_used - held + new_size;
        if (block == nullptr)
        {
            ++budget.allocations;
            core::memory::record_allocation(core::memory::tag::scripting, new_size);
        }
        else
        {
            core::memory::record_resize(core::memory::tag::scripting, held, new_size);
        }
        return grown;
    }

    // The debug hook: an instruction count stops the running call once it has spent its budget (luaL_error adds
    // the file and line the script was at); a line goes to the debugger.
    void debug_hook(lua_State* state, lua_Debug* event)
    {
        void* user_data = nullptr;
        lua_getallocf(state, &user_data);
        auto& budget = *static_cast<scripting::script_budget*>(user_data);
        if (event->event == LUA_HOOKLINE)
        {
            if (budget.debugger != nullptr)
            {
                budget.debugger->on_line(state, event);
            }
            return;
        }
        if (event->event != LUA_HOOKCOUNT || !budget.armed || budget.instruction_limit == 0)
        {
            return;
        }
        budget.instructions += k_hook_interval;
        if (budget.instructions > budget.instruction_limit)
        {
            luaL_error(state,
                       "the script ran more than %d instructions in one call (scripting.instruction_budget)",
                       static_cast<int>(std::min<std::uint64_t>(budget.instruction_limit, 2'000'000'000)));
        }
    }

    // The message for an out-of-memory error, which Lua raises without calling the message handler.
    std::string out_of_memory(const scripting::script_budget& budget)
    {
        if (budget.memory_limit == 0)
        {
            return "out of memory";
        }
        return "out of memory: the scripts' memory limit of " + std::to_string(budget.memory_limit >> 20) +
               " MiB is reached (scripting.memory_limit_mb)";
    }

    // The message handler of every protected call into a script: turns the
    // error object into a message that starts with the file and line of the
    // innermost script frame — errors a binding raises carry none of their
    // own — and appends a traceback. Built from the Lua API alone, so an
    // error inside it cannot skip a C++ destructor.
    int message_handler(lua_State* state)
    {
        if (lua_type(state, 1) != LUA_TSTRING)
        {
            if (luaL_callmeta(state, 1, "__tostring") != 0 && lua_type(state, -1) == LUA_TSTRING)
            {
                lua_replace(state, 1);
            }
            else
            {
                lua_pushfstring(state, "(error object is a %s value)", luaL_typename(state, 1));
                lua_replace(state, 1);
            }
        }
        lua_settop(state, 1);

        lua_Debug frame{};
        for (int level = 1; lua_getstack(state, level, &frame) != 0; ++level)
        {
            if (lua_getinfo(state, "Sl", &frame) == 0 || frame.currentline <= 0)
            {
                continue;
            }
            std::size_t length = 0;
            const char* message = lua_tolstring(state, 1, &length);
            const std::size_t source_length = std::strlen(frame.short_src);
            const bool located = length > source_length && std::strncmp(message, frame.short_src, source_length) == 0 &&
                                 message[source_length] == ':';
            if (!located)
            {
                lua_pushfstring(state, "%s:%d: %s", frame.short_src, frame.currentline, message);
                lua_replace(state, 1);
            }
            break;
        }

        // A debugger asked to stop on errors stops here, with the stack the error was raised in still intact.
        void* user_data = nullptr;
        lua_getallocf(state, &user_data);
        if (auto* debugger = static_cast<scripting::script_budget*>(user_data)->debugger)
        {
            debugger->on_error(state, lua_tostring(state, 1));
        }

        luaL_traceback(state, state, lua_tostring(state, 1), 1);
        return 1;
    }

    // Called as invoke_hook(self, name, ...): runs self[name](self, ...) when
    // self has a function of that name, and nothing when it has none. Runs
    // inside the protected call, so a failing lookup is caught too.
    int invoke_hook(lua_State* state)
    {
        const int count = lua_gettop(state);
        lua_pushvalue(state, 2);
        lua_gettable(state, 1);
        if (lua_isnil(state, -1))
        {
            return 0;
        }
        if (lua_isfunction(state, -1) == 0)
        {
            return luaL_error(state, "'%s' is a %s, not a function", lua_tostring(state, 2), luaL_typename(state, -1));
        }
        lua_pushvalue(state, 1);
        for (int argument = 3; argument <= count; ++argument)
        {
            lua_pushvalue(state, argument);
        }
        lua_call(state, count - 1, 0);
        return 0;
    }

    // True when @p value is a number with an integer representation in Lua.
    bool is_integer(const sol::object& value)
    {
        lua_State* state = value.lua_state();
        value.push(state);
        const bool integer = lua_isinteger(state, -1) != 0;
        lua_pop(state, 1);
        return integer;
    }

    // The field kind a property default of @p value declares, or
    // std::nullopt for a value that cannot be a property.
    std::optional<runtime::field_kind> kind_of(const sol::object& value)
    {
        switch (value.get_type())
        {
        case sol::type::boolean:
            return runtime::field_kind::boolean;
        case sol::type::number:
            return runtime::field_kind::number;
        case sol::type::string:
            return runtime::field_kind::string;
        case sol::type::userdata:
            if (value.is<core::math::vec2>())
            {
                return runtime::field_kind::vec2;
            }
            if (value.is<core::math::vec3>())
            {
                return runtime::field_kind::vec3;
            }
            if (value.is<core::math::vec4>())
            {
                return runtime::field_kind::vec4;
            }
            if (value.is<core::math::quat>())
            {
                return runtime::field_kind::quat;
            }
            return std::nullopt;
        default:
            return std::nullopt;
        }
    }

    // Reads the properties table @p table declares, in name order.
    std::vector<scripting::script_property> read_properties(const std::string& path, const sol::table& table)
    {
        std::vector<scripting::script_property> properties;
        const sol::object declared = table.raw_get<sol::object>("properties");
        if (declared.get_type() == sol::type::lua_nil)
        {
            return properties;
        }
        if (declared.get_type() != sol::type::table)
        {
            LOG_WRN("script '%s': 'properties' is a %s, not a table; ignored",
                    path.c_str(),
                    sol::type_name(declared.lua_state(), declared.get_type()).c_str());
            return properties;
        }
        for (const auto& [key, value] : declared.as<sol::table>())
        {
            if (key.get_type() != sol::type::string)
            {
                LOG_WRN("script '%s': a property is not named by a string; ignored", path.c_str());
                continue;
            }
            std::string name = key.as<std::string>();
            if (name == "node")
            {
                LOG_WRN("script '%s': 'node' is the behaviour's node, not a property; ignored", path.c_str());
                continue;
            }
            const std::optional<runtime::field_kind> kind = kind_of(value);
            if (!kind.has_value())
            {
                LOG_WRN("script '%s': property '%s' defaults to a %s; a property is a boolean, number, string, "
                        "vec2, vec3, vec4 or quat, so it is ignored",
                        path.c_str(),
                        name.c_str(),
                        sol::type_name(value.lua_state(), value.get_type()).c_str());
                continue;
            }
            scripting::script_property property;
            property.name = std::move(name);
            property.kind = *kind;
            property.initial = value;
            property.integer = *kind == runtime::field_kind::number && is_integer(value);
            properties.push_back(std::move(property));
        }
        std::sort(properties.begin(),
                  properties.end(),
                  [](const scripting::script_property& a, const scripting::script_property& b)
                  { return a.name < b.name; });
        return properties;
    }

    // The lifecycle hooks a class is checked for when it loads, in the order of their hook_bit bits.
    constexpr std::string_view k_lifecycle_hooks[] = {
        "on_start",
        "on_enable",
        "on_fixed_update",
        "on_update",
        "on_disable",
        "on_destroy",
        "on_collision_enter",
        "on_collision_stay",
        "on_collision_exit",
        "on_trigger_enter",
        "on_trigger_exit",
        "on_animation_state",
        "on_animation_event",
        "on_smart_object_use",
    };

    // Whether @p table, or a table its metatables' __index chain leads to, holds a function named @p name.
    // Raw lookups only, so no metamethod runs and nothing can raise an error; a chain through an __index
    // function is not followed.
    bool has_function(const sol::table& table, std::string_view name)
    {
        sol::table current = table;
        // A bound on the chain, so a metatable cycle cannot loop forever.
        for (int depth = 0; depth < 16 && current.valid(); ++depth)
        {
            const sol::object value = current.raw_get<sol::object>(name);
            if (value.get_type() != sol::type::lua_nil)
            {
                return value.get_type() == sol::type::function;
            }
            const sol::optional<sol::table> meta = current[sol::metatable_key];
            if (!meta)
            {
                return false;
            }
            const sol::object index = meta->raw_get<sol::object>("__index");
            if (index.get_type() != sol::type::table)
            {
                return false;
            }
            current = index.as<sol::table>();
        }
        return false;
    }

    // collectgarbage, limited to the options that only observe or help the collector: a script may not stop it,
    // or retune it for every other script.
    int limited_collectgarbage(lua_State* state)
    {
        static const char* const k_options[] = {"collect", "count", "step", "isrunning", nullptr};
        const int option = luaL_checkoption(state, 1, "collect", k_options);
        switch (option)
        {
        case 0:
            lua_gc(state, LUA_GCCOLLECT);
            lua_pushinteger(state, 0);
            return 1;
        case 1:
        {
            const int kilobytes = lua_gc(state, LUA_GCCOUNT);
            const int bytes = lua_gc(state, LUA_GCCOUNTB);
            lua_pushnumber(state, static_cast<lua_Number>(kilobytes) + static_cast<lua_Number>(bytes) / 1024.0);
            return 1;
        }
        case 2:
        {
            const auto step = static_cast<int>(luaL_optinteger(state, 2, 0));
            lua_pushboolean(state, lua_gc(state, LUA_GCSTEP, step));
            return 1;
        }
        default:
            lua_pushboolean(state, lua_gc(state, LUA_GCISRUNNING));
            return 1;
        }
    }

    // The profiler zone of a call to the script hook @p hook: one fixed name per lifecycle hook, so a zone
    // costs no string building, and one shared name for any other.
    [[maybe_unused]] const char* hook_zone_name(const char* hook) noexcept
    {
        constexpr std::pair<std::string_view, const char*> k_zones[] = {
            {"on_start", "lua on_start"},
            {"on_enable", "lua on_enable"},
            {"on_fixed_update", "lua on_fixed_update"},
            {"on_update", "lua on_update"},
            {"on_disable", "lua on_disable"},
            {"on_destroy", "lua on_destroy"},
            {"on_collision_enter", "lua on_collision_enter"},
            {"on_collision_stay", "lua on_collision_stay"},
            {"on_collision_exit", "lua on_collision_exit"},
            {"on_trigger_enter", "lua on_trigger_enter"},
            {"on_trigger_exit", "lua on_trigger_exit"},
            {"on_animation_state", "lua on_animation_state"},
            {"on_animation_event", "lua on_animation_event"},
            {"on_smart_object_use", "lua on_smart_object_use"},
        };
        const std::string_view name{hook};
        for (const auto& [known, zone] : k_zones)
        {
            if (name == known)
            {
                return zone;
            }
        }
        return "lua hook";
    }
} // namespace

void runtime::scripting::install_hook(lua_State* main, const script_budget& budget)
{
    int mask = budget.instruction_limit != 0 ? LUA_MASKCOUNT : 0;
    if (budget.debugger != nullptr && budget.debugger->wants_line_events())
    {
        mask |= LUA_MASKLINE;
    }
    lua_sethook(main, mask != 0 ? &debug_hook : nullptr, mask, k_hook_interval);
}

void runtime::scripting::raise(const std::string& message)
{
    throw std::runtime_error{message};
}

std::uint32_t runtime::scripting::hook_bit(std::string_view hook) noexcept
{
    for (std::size_t index = 0; index < std::size(k_lifecycle_hooks); ++index)
    {
        if (k_lifecycle_hooks[index] == hook)
        {
            return 1u << index;
        }
    }
    return 0;
}

bool runtime::scripting::script_class::defines(std::string_view hook) const noexcept
{
    const std::uint32_t bit = hook_bit(hook);
    return bit == 0 || (hooks & bit) != 0;
}

const runtime::scripting::script_property*
runtime::scripting::script_class::find_property(std::string_view name) const noexcept
{
    for (const script_property& property : properties)
    {
        if (property.name == name)
        {
            return &property;
        }
    }
    return nullptr;
}

std::optional<runtime::field_value> runtime::scripting::to_field_value(const sol::object& value,
                                                                       const script_property& property)
{
    switch (property.kind)
    {
    case field_kind::boolean:
        if (value.get_type() == sol::type::boolean)
        {
            return field_value{value.as<bool>()};
        }
        return std::nullopt;
    case field_kind::number:
        if (value.get_type() == sol::type::number)
        {
            return field_value{static_cast<float>(value.as<double>())};
        }
        return std::nullopt;
    case field_kind::string:
        if (value.get_type() == sol::type::string)
        {
            return field_value{value.as<std::string>()};
        }
        return std::nullopt;
    case field_kind::vec2:
        if (value.is<core::math::vec2>())
        {
            return field_value{value.as<core::math::vec2>()};
        }
        return std::nullopt;
    case field_kind::vec3:
        if (value.is<core::math::vec3>())
        {
            return field_value{value.as<core::math::vec3>()};
        }
        return std::nullopt;
    case field_kind::vec4:
        if (value.is<core::math::vec4>())
        {
            return field_value{value.as<core::math::vec4>()};
        }
        return std::nullopt;
    case field_kind::quat:
        if (value.is<core::math::quat>())
        {
            return field_value{value.as<core::math::quat>()};
        }
        return std::nullopt;
    default:
        return std::nullopt;
    }
}

std::optional<sol::object>
runtime::scripting::to_lua_value(const sol::state_view& lua, const field_value& value, const script_property& property)
{
    switch (property.kind)
    {
    case field_kind::boolean:
        if (const bool* flag = std::get_if<bool>(&value))
        {
            return sol::make_object(lua, *flag);
        }
        return std::nullopt;
    case field_kind::number:
    {
        double number = 0.0;
        if (const float* real = std::get_if<float>(&value))
        {
            number = static_cast<double>(*real);
        }
        else if (const int64_t* whole = std::get_if<int64_t>(&value))
        {
            number = static_cast<double>(*whole);
        }
        else
        {
            return std::nullopt;
        }
        // A property declared as an integer stays one while the value is whole.
        const auto whole = static_cast<lua_Integer>(number);
        if (property.integer && static_cast<double>(whole) == number)
        {
            return sol::make_object(lua, whole);
        }
        return sol::make_object(lua, number);
    }
    case field_kind::string:
        if (const std::string* text = std::get_if<std::string>(&value))
        {
            return sol::make_object(lua, *text);
        }
        return std::nullopt;
    case field_kind::vec2:
        if (const auto* vector = std::get_if<core::math::vec2>(&value))
        {
            return sol::make_object(lua, *vector);
        }
        return std::nullopt;
    case field_kind::vec3:
        if (const auto* vector = std::get_if<core::math::vec3>(&value))
        {
            return sol::make_object(lua, *vector);
        }
        return std::nullopt;
    case field_kind::vec4:
        if (const auto* vector = std::get_if<core::math::vec4>(&value))
        {
            return sol::make_object(lua, *vector);
        }
        return std::nullopt;
    case field_kind::quat:
        if (const auto* rotation = std::get_if<core::math::quat>(&value))
        {
            return sol::make_object(lua, *rotation);
        }
        return std::nullopt;
    default:
        return std::nullopt;
    }
}

sol::object runtime::scripting::copy_value(const sol::state_view& lua, const sol::object& value)
{
    // Booleans, numbers and strings are immutable in Lua; a math value is a
    // userdata a script can change in place, so it is copied.
    if (value.get_type() == sol::type::userdata)
    {
        if (value.is<core::math::vec2>())
        {
            return sol::make_object(lua, value.as<core::math::vec2>());
        }
        if (value.is<core::math::vec3>())
        {
            return sol::make_object(lua, value.as<core::math::vec3>());
        }
        if (value.is<core::math::vec4>())
        {
            return sol::make_object(lua, value.as<core::math::vec4>());
        }
        if (value.is<core::math::quat>())
        {
            return sol::make_object(lua, value.as<core::math::quat>());
        }
    }
    return value;
}

runtime::script_host::state::state(const scripting::script_budget& limits)
    : budget{.instruction_limit = limits.instruction_limit, .memory_limit = limits.memory_limit},
      lua{sol::default_at_panic, &allocate, &budget}
{
}

runtime::scripting::script_class& runtime::script_host::state::acquire(const std::string& path)
{
    auto it = scripts.find(path);
    if (it != scripts.end())
    {
        // A script that failed to load is tried again: the file may have
        // been fixed (a Release build has no watcher to notice).
        if (!it->second->loaded)
        {
            load(*it->second);
        }
        return *it->second;
    }

    auto created = std::make_unique<scripting::script_class>();
    created->path = path;
    created->instance_meta = lua.create_table();
    scripting::script_class& script = *created;
    scripts.emplace(path, std::move(created));
    load(script);
    // Watched even when the load failed, so fixing the file brings it in.
    watch_file(script);
    return script;
}

bool runtime::script_host::state::load(scripting::script_class& script)
{
    PROFILE_SCOPE("lua load script");
    std::string text;
    std::string error;
    if (!core::default_vfs().read_text_file(core::os::utf8_path(script.path), text, &error))
    {
        LOG_ERR("script '%s' did not load: %s", script.path.c_str(), error.c_str());
        return false;
    }
    // A visual script is a graph, whose Lua is generated here, as it is
    // loaded, so it reloads as its file changes as any script does.
    if (assets::is_visual_script_path(script.path))
    {
        std::optional<assets::visual_script_program> program = assets::generate_visual_script(text, script.path, error);
        if (!program.has_value())
        {
            LOG_ERR("script '%s' did not load: %s", script.path.c_str(), error.c_str());
            return false;
        }
        text = std::move(program->source);
    }
    // Editors may save a UTF-8 byte-order mark, which the Lua parser rejects.
    constexpr std::string_view k_byte_order_mark = "\xEF\xBB\xBF";
    const std::size_t skip = std::string_view{text}.starts_with(k_byte_order_mark) ? k_byte_order_mark.size() : 0;

    lua_State* raw = lua.lua_state();
    const int top = lua_gettop(raw);
    lua_pushcfunction(raw, &message_handler);
    const std::string chunk_name = "@" + script.path;
    // Text only: a precompiled chunk could crash the interpreter.
    int status = luaL_loadbufferx(raw, text.data() + skip, text.size() - skip, chunk_name.c_str(), "t");
    if (status == LUA_OK)
    {
        // The chunk runs in an environment of its own that reads through to
        // the shared globals, so the globals one script assigns stay its own.
        // Its _G is the environment too, and its metatable is hidden, so a
        // script has no handle on the shared global table to change it for
        // every other script.
        lua_newtable(raw);
        lua_newtable(raw);
        lua_pushglobaltable(raw);
        lua_setfield(raw, -2, "__index");
        lua_pushboolean(raw, 0);
        lua_setfield(raw, -2, "__metatable");
        lua_setmetatable(raw, -2);
        lua_pushvalue(raw, -1);
        lua_setfield(raw, -2, "_G");
        lua_setupvalue(raw, -2, 1);
        const scripting::budget_scope armed{budget};
        status = lua_pcall(raw, 0, 1, top + 1);
    }
    if (status != LUA_OK)
    {
        const char* message = lua_tostring(raw, -1);
        const std::string reason =
            status == LUA_ERRMEM ? out_of_memory(budget) : (message != nullptr ? message : "(no message)");
        LOG_ERR("script '%s' did not load: %s", script.path.c_str(), reason.c_str());
        lua_settop(raw, top);
        return false;
    }
    if (lua_istable(raw, -1) == 0)
    {
        LOG_ERR("script '%s' did not load: it returned a %s, not a table", script.path.c_str(), luaL_typename(raw, -1));
        lua_settop(raw, top);
        return false;
    }
    sol::table table{raw, -1};
    lua_settop(raw, top);

    script.properties = read_properties(script.path, table);
    script.hooks = 0;
    for (const std::string_view hook : k_lifecycle_hooks)
    {
        if (has_function(table, hook))
        {
            script.hooks |= scripting::hook_bit(hook);
        }
    }
    script.table = table;
    script.instance_meta.raw_set("__index", table);
    script.loaded = true;
    return true;
}

bool runtime::script_host::state::reload(scripting::script_class& script)
{
    const std::vector<scripting::script_property> previous = script.properties;
    if (!load(script))
    {
        LOG_WRN("script '%s' changed but did not reload; the version already loaded keeps running",
                script.path.c_str());
        return false;
    }
    // A copy: a hook run while re-binding may end a behaviour.
    const std::vector<lua_behavior*> bound = script.behaviors;
    for (lua_behavior* behavior : bound)
    {
        if (std::find(script.behaviors.begin(), script.behaviors.end(), behavior) != script.behaviors.end())
        {
            rebind(*behavior, previous);
        }
    }
    // A copy too: a user may go while another re-binds.
    const std::vector<scripting::script_user*> users = script.users;
    for (scripting::script_user* user : users)
    {
        if (std::find(script.users.begin(), script.users.end(), user) != script.users.end())
        {
            user->rebind(previous);
        }
    }
    LOG_INF("Reloaded script '%s' (%zu behaviour(s))", script.path.c_str(), script.behaviors.size());
    return true;
}

sol::table runtime::script_host::state::make_self(const scripting::script_class& script)
{
    sol::table self = lua.create_table();
    self[sol::metatable_key] = script.instance_meta;
    for (const scripting::script_property& property : script.properties)
    {
        self.raw_set(property.name, scripting::copy_value(lua, property.initial));
    }
    return self;
}

bool runtime::script_host::state::call(const sol::table& self,
                                       const char* hook,
                                       const double* delta_time,
                                       std::span<const sol::object> args,
                                       std::string& error)
{
    PROFILE_SCOPE(hook_zone_name(hook));
    lua_State* raw = lua.lua_state();
    const int top = lua_gettop(raw);
    lua_pushcfunction(raw, &message_handler);
    lua_pushcfunction(raw, &invoke_hook);
    self.push(raw);
    lua_pushstring(raw, hook);
    int arguments = 2;
    if (delta_time != nullptr)
    {
        lua_pushnumber(raw, static_cast<lua_Number>(*delta_time));
        ++arguments;
    }
    for (const sol::object& argument : args)
    {
        argument.push(raw);
        ++arguments;
    }
    int status = LUA_OK;
    {
        const scripting::budget_scope armed{budget};
        status = lua_pcall(raw, arguments, 0, top + 1);
    }
    if (status == LUA_ERRMEM)
    {
        error = out_of_memory(budget);
    }
    else if (status != LUA_OK)
    {
        const char* message = lua_tostring(raw, -1);
        error = message != nullptr ? message : "(no message)";
    }
    lua_settop(raw, top);
    if (status == LUA_ERRMEM)
    {
        // Hand back what the stopped call left unreachable before the next one runs into the limit too.
        lua_gc(raw, LUA_GCCOLLECT);
    }
    return status == LUA_OK;
}

bool runtime::script_host::state::call_function(const sol::object& function,
                                                std::span<const sol::object> args,
                                                std::string& error,
                                                sol::object* result)
{
    return call_function(
        function, args, error, result != nullptr ? std::span<sol::object>{result, 1} : std::span<sol::object>{});
}

bool runtime::script_host::state::call_function(const sol::object& function,
                                                std::span<const sol::object> args,
                                                std::string& error,
                                                std::span<sol::object> results)
{
    PROFILE_SCOPE("lua listener");
    lua_State* raw = lua.lua_state();
    const int top = lua_gettop(raw);
    lua_pushcfunction(raw, &message_handler);
    function.push(raw);
    for (const sol::object& argument : args)
    {
        argument.push(raw);
    }
    int status = LUA_OK;
    {
        const scripting::budget_scope armed{budget};
        status = lua_pcall(raw, static_cast<int>(args.size()), static_cast<int>(results.size()), top + 1);
    }
    if (status == LUA_ERRMEM)
    {
        error = out_of_memory(budget);
    }
    else if (status != LUA_OK)
    {
        const char* message = lua_tostring(raw, -1);
        error = message != nullptr ? message : "(no message)";
    }
    else
    {
        const int count = static_cast<int>(results.size());
        for (int index = 0; index < count; ++index)
        {
            results[static_cast<std::size_t>(index)] = sol::object{raw, index - count};
        }
    }
    lua_settop(raw, top);
    if (status == LUA_ERRMEM)
    {
        lua_gc(raw, LUA_GCCOLLECT);
    }
    return status == LUA_OK;
}

std::uint64_t runtime::script_host::state::subscribe(const std::string& name, lua_behavior& owner, sol::object function)
{
    const std::uint64_t id = next_listener_id++;
    listeners[name].push_back(listener{id, &owner, std::move(function)});
    return id;
}

bool runtime::script_host::state::unsubscribe(std::uint64_t id)
{
    for (auto& [name, list] : listeners)
    {
        const auto found =
            std::find_if(list.begin(), list.end(), [id](const listener& entry) { return entry.id == id; });
        if (found != list.end())
        {
            list.erase(found);
            return true;
        }
    }
    return false;
}

void runtime::script_host::state::drop_listeners(const lua_behavior& owner)
{
    // The handlers the behaviour set run no more.
    std::erase_if(handler_owners,
                  [&owner](const std::weak_ptr<lua_behavior*>& entry)
                  {
                      const std::shared_ptr<lua_behavior*> slot = entry.lock();
                      if (slot != nullptr && *slot == &owner)
                      {
                          *slot = nullptr;
                      }
                      return slot == nullptr || *slot == nullptr;
                  });
    // What the behaviour pressed through input.simulate and still holds is let go of with it.
    if (input_simulator != nullptr)
    {
        input_simulator->release(reinterpret_cast<core::input_simulator::owner_id>(&owner));
    }
    for (auto& [name, list] : listeners)
    {
        std::erase_if(list, [&owner](const listener& entry) { return entry.owner == &owner; });
    }
    for (widget_callbacks& entry : widgets)
    {
        if (entry.click_owner == &owner)
        {
            entry.click_owner = nullptr;
            entry.on_click = sol::object{};
        }
        if (entry.hover_owner == &owner)
        {
            entry.hover_owner = nullptr;
            entry.on_hover = sol::object{};
        }
        std::erase_if(entry.handlers,
                      [&owner](const widget_callbacks::handler& handler) { return handler.owner == &owner; });
    }
    std::erase_if(widgets,
                  [](const widget_callbacks& entry)
                  { return entry.click_owner == nullptr && entry.hover_owner == nullptr && entry.handlers.empty(); });
    std::erase_if(model_spawns, [&owner](const std::unique_ptr<model_spawn>& entry) { return entry->owner == &owner; });
}

void runtime::script_host::state::emit(std::string_view name, const sol::object& payload)
{
    // Deep enough for events that trigger one another, shallow enough to stop one that triggers itself.
    constexpr int k_max_depth = 16;
    const auto found = listeners.find(name);
    if (found == listeners.end() || found->second.empty())
    {
        return;
    }
    if (emit_depth >= k_max_depth)
    {
        scripting::raise("event '" + std::string{name} + "' is emitted more than " + std::to_string(k_max_depth) +
                         " levels deep; does a listener emit the event it listens to?");
    }
    // The ids as they stand: a listener can subscribe or unsubscribe others, or itself, while it runs.
    std::vector<std::uint64_t> ids;
    ids.reserve(found->second.size());
    for (const listener& entry : found->second)
    {
        ids.push_back(entry.id);
    }
    ++emit_depth;
    const sol::object arguments[] = {payload};
    for (const std::uint64_t id : ids)
    {
        const auto list = listeners.find(name);
        if (list == listeners.end())
        {
            break;
        }
        const auto entry = std::find_if(
            list->second.begin(), list->second.end(), [id](const listener& candidate) { return candidate.id == id; });
        if (entry == list->second.end() || entry->owner->has_failed())
        {
            continue;
        }
        // Copied: the listener may remove itself, and the list may grow, while it runs.
        const listener called = *entry;
        lua_behavior* previous = running;
        running = called.owner;
        std::string error;
        const bool succeeded = call_function(called.function, arguments, error);
        running = previous;
        if (!succeeded)
        {
            fail(*called.owner, "a listener", scripting::join({error, " (event '", name, "')"}));
        }
    }
    --emit_depth;
}

void runtime::script_host::state::watch_file(scripting::script_class& script)
{
    if constexpr (!k_hot_reload)
    {
        (void)script;
        return;
    }
    const core::vfs& files = core::default_vfs();
    const std::filesystem::path native = files.resolve(core::os::utf8_path(script.path));
    const std::filesystem::path directory = native.parent_path();
    std::error_code error;
    if (directory.empty() || !std::filesystem::is_directory(directory, error))
    {
        return;
    }
    script.file_key = files.canonical_key(native);
    const std::string directory_key = files.canonical_key(directory);
    const bool watched = std::any_of(
        watches.begin(), watches.end(), [&](const watch& entry) { return entry.directory == directory_key; });
    if (!watched)
    {
        watches.push_back(watch{directory_key, core::os::directory_watcher{directory, false}});
    }
}

void runtime::script_host::state::poll_changes(double delta_seconds)
{
    since_poll += delta_seconds;
    if (since_poll < k_poll_interval)
    {
        return;
    }
    since_poll = 0.0;

    const core::vfs& files = core::default_vfs();
    std::vector<scripting::script_class*> changed;
    for (watch& entry : watches)
    {
        for (const core::os::file_change& change : entry.watcher.poll())
        {
            if (change.change == core::os::file_change::kind::removed)
            {
                continue;
            }
            const std::string key = files.canonical_key(change.path);
            for (auto& [path, script] : scripts)
            {
                if (script->file_key == key && std::find(changed.begin(), changed.end(), script.get()) == changed.end())
                {
                    changed.push_back(script.get());
                }
            }
        }
    }
    for (scripting::script_class* script : changed)
    {
        reload(*script);
    }
}

runtime::script_host::script_host() = default;

runtime::script_host::~script_host()
{
    if (m_state)
    {
        quit();
    }
}

void runtime::script_host::init(const engine_services& services)
{
    LOG_INF("Init Script Host (%s)", LUA_RELEASE);
    if (services.systems == nullptr || services.input == nullptr || services.time == nullptr)
    {
        throw std::invalid_argument{"script_host::init: the scheduler, the input and the clock are required"};
    }
    scheduler& systems = *services.systems;
    const scripting_settings limits =
        services.settings != nullptr ? services.settings->scripting : scripting_settings{};
    m_state = std::make_unique<state>(scripting::script_budget{
        .instruction_limit = limits.instruction_budget,
        .memory_limit = static_cast<std::size_t>(limits.memory_limit_mb) << 20,
    });
    sol::state& lua = m_state->lua;
    // Coroutines a script creates inherit the hook.
    scripting::install_hook(lua.lua_state(), m_state->budget);

    // A small, safe library: nothing that reaches the file system or the
    // process (io, os, package), no debug library, and no way to run a file
    // behind the VFS's back or to load a precompiled chunk.
    lua.open_libraries(
        sol::lib::base, sol::lib::string, sol::lib::table, sol::lib::math, sol::lib::utf8, sol::lib::coroutine);
    lua["dofile"] = sol::lua_nil;
    lua["loadfile"] = sol::lua_nil;
    lua["load"] = sol::lua_nil;
    lua_State* raw = lua.lua_state();
    lua_pushcfunction(raw, &limited_collectgarbage);
    lua_setglobal(raw, "collectgarbage");
    // The string metatable is shared by every string; hidden, so a script cannot reach the string library
    // through it.
    lua_pushliteral(raw, "");
    if (lua_getmetatable(raw, -1) != 0)
    {
        lua_pushboolean(raw, 0);
        lua_setfield(raw, -2, "__metatable");
        lua_pop(raw, 1);
    }
    lua_pop(raw, 1);

    scripting::bind_math(lua);
    m_state->events = services.events;
#if ALPHA_WITH_PHYSICS
    m_state->physics = services.physics;
#endif
    m_state->window = services.window;
    m_state->services = &services;
    scripting::bind_world(
        lua, *services.input, *services.time, services.settings != nullptr ? &services.settings->input : nullptr);
    scripting::bind_input_simulation(*m_state);
#if ALPHA_WITH_PHYSICS
    scripting::bind_physics(*m_state);
    scripting::bind_navigation(*m_state);
#endif
#if ALPHA_WITH_AUDIO
    scripting::bind_audio(*m_state);
#endif
#if ALPHA_WITH_NETWORKING
    scripting::bind_networking(*m_state);
#endif
    scripting::bind_events(*m_state);
    scripting::bind_ui(*m_state);
    scripting::bind_scenes(*m_state);
    scripting::bind_localization(*m_state);
    scripting::bind_settings(*m_state);
    scripting::bind_content(*m_state);
    scripting::bind_crowd(*m_state);
    scripting::bind_world_streaming(*m_state);
    scripting::bind_wind(*m_state);
    scripting::bind_time_of_day(*m_state);
    scripting::bind_assets(*m_state);
    scripting::bind_materials(*m_state);
    scripting::bind_render(*m_state);
    scripting::bind_renderables(*m_state);
    scripting::bind_saves(*m_state);
    scripting::bind_ai(*m_state);
    scripting::bind_gameplay(*m_state);

    // Runs while paused too: a pause menu may load a level.
    m_scene_loads = systems.add(
        stage::update,
        "script_scene_loads",
        [this](const frame_time&)
        {
            if (m_state)
            {
                m_state->apply_scene_loads();
            }
        },
        system_options{.order = engine_order::script_scene_loads, .while_paused = true});

    m_collect_after_load = limits.collect_after_load;
    m_loads_seen = services.scenes != nullptr ? services.scenes->load_count() : 0;
    m_loads_collected = m_loads_seen;
    // Runs while paused too: a paused game's UI scripts still make garbage.
    m_garbage_step = systems.add(
        stage::update,
        "script_garbage",
        [this](const frame_time& frame) { collect_frame(frame); },
        system_options{.order = engine_order::script_garbage, .while_paused = true});

    if (limits.debugger_port != 0)
    {
#if defined(ALPHAENGINE_TOOLS)
        auto debugger = std::make_unique<scripting::script_debugger>(raw, m_state->budget);
        std::string error;
        if (debugger->listen(static_cast<std::uint16_t>(limits.debugger_port), &error))
        {
            LOG_INF("Script debugger listening on 127.0.0.1:%u (Debug Adapter Protocol)", limits.debugger_port);
            m_state->budget.debugger = debugger.get();
            m_state->debugger = std::move(debugger);
            // A tool: serves the editor once a frame, also while the game is paused.
            m_debugger_poll = systems.add(
                stage::update,
                "script_debugger",
                [this](const frame_time&)
                {
                    if (m_state && m_state->debugger)
                    {
                        m_state->debugger->poll(0);
                    }
                },
                system_options{.order = engine_order::script_reload, .while_paused = true});
            if (limits.debugger_wait)
            {
                m_state->debugger->wait_for_client();
            }
        }
        else
        {
            LOG_WRN("The script debugger cannot listen on port %u: %s", limits.debugger_port, error.c_str());
        }
#else
        LOG_WRN("The script debugger is in tools builds only; scripting.debugger_port is ignored");
#endif
    }

    if constexpr (k_hot_reload)
    {
        // A tool, not game logic: it counts real time and keeps polling
        // while the game is paused.
        m_reload_poll = systems.add(
            stage::update,
            "script_reload",
            [this](const frame_time& time)
            {
                if (m_state)
                {
                    m_state->poll_changes(time.unscaled_delta);
                }
            },
            system_options{.order = engine_order::script_reload, .while_paused = true});
    }
}

void runtime::script_host::quit()
{
    LOG_INF("Quit Script Host");
    m_reload_poll.reset();
    m_scene_loads.reset();
    m_debugger_poll.reset();
    m_garbage_step.reset();
    if (!m_state)
    {
        return;
    }
    m_state->bus_subscriptions.clear();
    scripting::forget_utility_inputs(*m_state);
    if (m_state->input_simulator != nullptr)
    {
        m_state->input_simulator->release_all();
    }
    if (m_state->environment != nullptr)
    {
        if (m_state->services != nullptr && m_state->services->renderer != nullptr)
        {
            m_state->services->renderer->set_environment(nullptr);
        }
        m_state->environment.reset();
    }
    m_state->budget.debugger = nullptr;
    m_state->debugger.reset();
    // Normally none is left: the scenes, and every behaviour in them, are
    // gone by now. One that is still alive lets go of the Lua state here and
    // stays idle.
    for (auto& [path, script] : m_state->scripts)
    {
        for (lua_behavior* behavior : script->behaviors)
        {
            state::detach(*behavior);
        }
        script->behaviors.clear();
        for (scripting::script_user* user : script->users)
        {
            user->detach();
        }
        script->users.clear();
    }
    m_state->listeners.clear();
    m_state->widgets.clear();
    m_state->model_spawns.clear();
    m_state->scene_loads.clear();
    m_state.reset();
}

bool runtime::script_host::reload(std::string_view path)
{
    if (!m_state)
    {
        return false;
    }
    const auto it = m_state->scripts.find(path);
    if (it == m_state->scripts.end())
    {
        return false;
    }
    return m_state->reload(*it->second);
}

runtime::script_host::state* runtime::script_host::get_state() noexcept
{
    return m_state.get();
}

runtime::script_host::memory_stats runtime::script_host::memory() const noexcept
{
    if (!m_state)
    {
        return {};
    }
    return {.bytes = m_state->budget.memory_used, .allocations = m_state->budget.allocations};
}

void runtime::script_host::collect_frame(const frame_time& frame)
{
    if (!m_state)
    {
        return;
    }
    lua_State* lua = m_state->lua.lua_state();
    const scene_manager* scenes = m_state->services != nullptr ? m_state->services->scenes : nullptr;
    // A load made during the previous frame, or before the first, has had its scripts started by this frame's
    // update, unless the game is paused, which runs no hook: the collection then waits for the game to run.
    if (m_collect_after_load && m_loads_seen != m_loads_collected && frame.time_scale > 0.0)
    {
        PROFILE_SCOPE("lua collect after load");
        const std::size_t before = m_state->budget.memory_used;
        const auto start = std::chrono::steady_clock::now();
        for (int i = 0; i < k_collections_after_load; ++i)
        {
            lua_gc(lua, LUA_GCCOLLECT);
        }
        const double milliseconds =
            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
        LOG_DBG("Collected the script state after a scene load: %.2f MiB to %.2f MiB in %.2f ms",
                static_cast<double>(before) / (1024.0 * 1024.0),
                static_cast<double>(m_state->budget.memory_used) / (1024.0 * 1024.0),
                milliseconds);
        m_loads_collected = m_loads_seen;
    }
    else
    {
        lua_gc(lua, LUA_GCSTEP, garbage_step_kib(lua_gc(lua, LUA_GCCOUNT)));
    }
    if (scenes != nullptr)
    {
        m_loads_seen = scenes->load_count();
    }
}

void runtime::script_host::collect_garbage()
{
    if (m_state)
    {
        lua_gc(m_state->lua.lua_state(), LUA_GCCOLLECT);
    }
}

std::uint16_t runtime::script_host::debugger_port() const noexcept
{
    return m_state && m_state->debugger ? m_state->debugger->port() : std::uint16_t{0};
}

bool runtime::script_host::debugger_attached() const noexcept
{
    return m_state && m_state->debugger && m_state->debugger->attached();
}
