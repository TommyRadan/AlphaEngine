// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file save_bindings.cpp
 * @brief The @c saves table, a scripted behaviour's save game state
 *        (@c on_save / @c on_load), and the JSON form that state is saved in
 *        (runtime/scripting/lua_behavior.hpp lists the API,
 *        runtime/save_game.hpp the save games).
 *
 * A script's state is plain data: @c nil, booleans, numbers, strings, the
 * math values and tables of them. A math value is written as a one-key
 * object naming its type, @c {"$vec3": [x, y, z]}, so it reads back as
 * the same type; a quaternion as @c {"$quat": [w, x, y, z]}. A sequence is
 * an array and a table of string keys an object; any other table (the
 * integer keys of an inventory, a sparse or mixed table, one whose only
 * key starts with @c '$') a list of key / value pairs,
 * @c {"$pairs": [[k, v], ...]}.
 */

#define LOG_CATEGORY "script"

#include <runtime/scripting/lua_state.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <nlohmann/json.hpp>

#include <core/event_engine.hpp>
#include <core/log.hpp>
#include <core/math/quat.hpp>
#include <core/math/vec2.hpp>
#include <core/math/vec3.hpp>
#include <core/math/vec4.hpp>
#include <runtime/engine_services.hpp>
#include <runtime/save_game.hpp>
#include <runtime/scripting/lua_behavior.hpp>

namespace
{
    using json = nlohmann::ordered_json;
    using runtime::scripting::raise;

    // How deep a script's state may nest; deeper is taken for a cycle.
    constexpr int k_max_depth = 64;

    bool encode(const sol::object& value, json& out, int depth, std::string& error);

    bool encode_table(const sol::table& table, json& out, int depth, std::string& error)
    {
        // A sequence (keys 1 to n, n at least 1, no holes) is an array, a
        // table of string keys an object, and any other table (integer keys
        // of a map, a sparse or mixed table, or one whose only key starts
        // with '$', which would read back as a math value) a list of
        // key / value pairs under "$pairs".
        std::size_t count = 0;
        bool string_keys = true;
        std::int64_t largest = 0;
        bool integer_keys = true;
        for (const auto& [key, entry] : table)
        {
            (void)entry;
            ++count;
            if (key.get_type() != sol::type::string)
            {
                string_keys = false;
            }
            if (key.get_type() == sol::type::number && key.is<std::int64_t>() && key.as<std::int64_t>() >= 1)
            {
                largest = std::max(largest, key.as<std::int64_t>());
            }
            else
            {
                integer_keys = false;
            }
        }
        if (integer_keys && count > 0 && static_cast<std::size_t>(largest) == count)
        {
            out = json::array();
            for (std::size_t i = 1; i <= count; ++i)
            {
                json encoded;
                if (!encode(table[i], encoded, depth + 1, error))
                {
                    return false;
                }
                out.push_back(std::move(encoded));
            }
            return true;
        }
        if (string_keys && !(count == 1 && (*table.begin()).first.as<std::string>().starts_with('$')))
        {
            out = json::object();
            for (const auto& [key, entry] : table)
            {
                json encoded;
                if (!encode(entry, encoded, depth + 1, error))
                {
                    return false;
                }
                out[key.as<std::string>()] = std::move(encoded);
            }
            return true;
        }
        json pairs = json::array();
        for (const auto& [key, entry] : table)
        {
            const sol::type kind = key.get_type();
            if (kind != sol::type::string && kind != sol::type::number && kind != sol::type::boolean)
            {
                error = "a table has a key that is not a string, a number or a boolean";
                return false;
            }
            json encoded_key;
            json encoded_value;
            if (!encode(key, encoded_key, depth + 1, error) || !encode(entry, encoded_value, depth + 1, error))
            {
                return false;
            }
            pairs.push_back(json::array({std::move(encoded_key), std::move(encoded_value)}));
        }
        out = json{{"$pairs", std::move(pairs)}};
        return true;
    }

    bool encode(const sol::object& value, json& out, int depth, std::string& error)
    {
        if (depth > k_max_depth)
        {
            error = "nested too deeply (a table that holds itself?)";
            return false;
        }
        switch (value.get_type())
        {
        case sol::type::lua_nil:
        case sol::type::none:
            out = nullptr;
            return true;
        case sol::type::boolean:
            out = value.as<bool>();
            return true;
        case sol::type::number:
            if (value.is<std::int64_t>())
            {
                out = value.as<std::int64_t>();
                return true;
            }
            if (!std::isfinite(value.as<double>()))
            {
                error = "a number that is not finite";
                return false;
            }
            out = value.as<double>();
            return true;
        case sol::type::string:
            out = value.as<std::string>();
            return true;
        case sol::type::table:
            return encode_table(value.as<sol::table>(), out, depth, error);
        case sol::type::userdata:
            if (value.is<core::math::vec2>())
            {
                const auto v = value.as<core::math::vec2>();
                out = json{{"$vec2", json::array({v.x, v.y})}};
                return true;
            }
            if (value.is<core::math::vec3>())
            {
                const auto v = value.as<core::math::vec3>();
                out = json{{"$vec3", json::array({v.x, v.y, v.z})}};
                return true;
            }
            if (value.is<core::math::vec4>())
            {
                const auto v = value.as<core::math::vec4>();
                out = json{{"$vec4", json::array({v.x, v.y, v.z, v.w})}};
                return true;
            }
            if (value.is<core::math::quat>())
            {
                const auto q = value.as<core::math::quat>();
                out = json{{"$quat", json::array({q.w, q.x, q.y, q.z})}};
                return true;
            }
            error = "a value of an engine type with no data form (a node, an asset, ...)";
            return false;
        default:
            error = std::string{"a value of type "} + sol::type_name(value.lua_state(), value.get_type());
            return false;
        }
    }

    // The numbers of @p value, an array of @p count numbers; empty otherwise.
    std::vector<float> numbers(const json& value, std::size_t count)
    {
        std::vector<float> read;
        if (!value.is_array() || value.size() != count)
        {
            return read;
        }
        for (const json& number : value)
        {
            if (!number.is_number())
            {
                return {};
            }
            read.push_back(number.get<float>());
        }
        return read;
    }

    sol::object decode(sol::state_view lua, const json& value)
    {
        if (value.is_null())
        {
            return sol::lua_nil;
        }
        if (value.is_boolean())
        {
            return sol::make_object(lua, value.get<bool>());
        }
        if (value.is_number_integer())
        {
            return sol::make_object(lua, value.get<std::int64_t>());
        }
        if (value.is_number())
        {
            return sol::make_object(lua, value.get<double>());
        }
        if (value.is_string())
        {
            return sol::make_object(lua, value.get<std::string>());
        }
        if (value.is_array())
        {
            sol::table table = lua.create_table(static_cast<int>(value.size()), 0);
            for (std::size_t i = 0; i < value.size(); ++i)
            {
                table[i + 1] = decode(lua, value[i]);
            }
            return table;
        }
        if (value.size() == 1)
        {
            const auto entry = value.begin();
            if (entry.key() == "$vec2")
            {
                if (const std::vector<float> v = numbers(entry.value(), 2); !v.empty())
                {
                    return sol::make_object(lua, core::math::vec2{v[0], v[1]});
                }
            }
            else if (entry.key() == "$vec3")
            {
                if (const std::vector<float> v = numbers(entry.value(), 3); !v.empty())
                {
                    return sol::make_object(lua, core::math::vec3{v[0], v[1], v[2]});
                }
            }
            else if (entry.key() == "$vec4")
            {
                if (const std::vector<float> v = numbers(entry.value(), 4); !v.empty())
                {
                    return sol::make_object(lua, core::math::vec4{v[0], v[1], v[2], v[3]});
                }
            }
            else if (entry.key() == "$pairs" && entry.value().is_array())
            {
                sol::table table = lua.create_table();
                for (const json& pair : entry.value())
                {
                    if (pair.is_array() && pair.size() == 2 && !pair[0].is_null() && !pair[0].is_structured())
                    {
                        table.set(decode(lua, pair[0]), decode(lua, pair[1]));
                    }
                }
                return table;
            }
            else if (entry.key() == "$quat")
            {
                if (const std::vector<float> v = numbers(entry.value(), 4); !v.empty())
                {
                    return sol::make_object(lua, core::math::quat{v[0], v[1], v[2], v[3]});
                }
            }
        }
        sol::table table = lua.create_table(0, static_cast<int>(value.size()));
        for (auto it = value.begin(); it != value.end(); ++it)
        {
            table[it.key()] = decode(lua, it.value());
        }
        return table;
    }

    // The engine's save games; an error when the host has none.
    runtime::save_games& saves_of(const runtime::script_host::state& host)
    {
        if (host.services == nullptr || host.services->saves == nullptr)
        {
            raise("there are no save games in this engine");
        }
        return *host.services->saves;
    }

    void check_slot(std::string_view slot)
    {
        if (!runtime::save_games::valid_slot(slot))
        {
            raise("'" + std::string{slot} +
                  "' is not a slot name: 1 to 64 ASCII letters, digits, underscores and hyphens");
        }
    }
} // namespace

std::optional<std::string> runtime::scripting::to_json_text(const sol::object& value, std::string& error)
{
    json out;
    if (!encode(value, out, 0, error))
    {
        return std::nullopt;
    }
    return out.dump(-1, ' ', false, json::error_handler_t::replace);
}

sol::object runtime::scripting::from_json_text(sol::state_view lua, std::string_view text)
{
    const json parsed = json::parse(text, nullptr, false);
    if (parsed.is_discarded())
    {
        return sol::lua_nil;
    }
    return decode(std::move(lua), parsed);
}

bool runtime::lua_behavior::save_state(std::optional<std::string>& saved, std::string& error)
{
    saved.reset();
    instance& state = *m_instance;
    if (!state.started && state.pending_state)
    {
        // A restored state the script has not been handed yet: on_save would answer for a fresh start.
        saved = state.pending_state;
        return true;
    }
    if (state.host == nullptr || !is_loaded() || state.failed)
    {
        return true;
    }
    const sol::object hook = state.self["on_save"];
    if (hook.get_type() != sol::type::function)
    {
        return true;
    }
    if (!state.node_bound)
    {
        // self.node, as a hook has it.
        state.self.raw_set("node", scripting::make_node_ref(owner()));
        state.node_bound = true;
    }
    script_host::state& host = *state.host;
    lua_behavior* previous = host.running;
    host.running = this;
    const sol::object self = state.self;
    sol::object result;
    std::string raised;
    const bool succeeded = host.call_function(hook, std::span<const sol::object>{&self, 1}, raised, &result);
    host.running = previous;
    if (!succeeded)
    {
        script_host::state::fail(*this, "on_save", raised);
        error = m_script + ": on_save failed: " + raised;
        return false;
    }
    if (!result.valid() || result.get_type() == sol::type::lua_nil)
    {
        return true;
    }
    std::string reason;
    saved = scripting::to_json_text(result, reason);
    if (!saved.has_value())
    {
        error = m_script + ": on_save returned what a save cannot hold (" + reason + ")";
        return false;
    }
    return true;
}

void runtime::lua_behavior::after_start(std::function<void()> action)
{
    instance& state = *m_instance;
    if (state.started)
    {
        action();
        return;
    }
    state.after_start.push_back(std::move(action));
}

std::optional<std::int64_t> runtime::lua_behavior::pending_game_version() const noexcept
{
    const instance& state = *m_instance;
    return !state.started && state.pending_state ? std::optional<std::int64_t>{state.pending_version} : std::nullopt;
}

void runtime::lua_behavior::restore_state(std::string saved, std::int64_t game_version)
{
    instance& state = *m_instance;
    const bool queued = state.pending_state.has_value();
    state.pending_state = std::move(saved);
    state.pending_version = game_version;
    if (queued)
    {
        // The action already waiting for the start hands over the latest state.
        return;
    }
    after_start(
        [this]
        {
            instance& state = *m_instance;
            if (!state.pending_state)
            {
                return;
            }
            const std::string saved = std::move(*state.pending_state);
            const std::int64_t game_version = state.pending_version;
            state.pending_state.reset();
            if (state.host == nullptr || !is_loaded() || state.failed)
            {
                return;
            }
            const sol::object hook = state.self["on_load"];
            if (hook.get_type() != sol::type::function)
            {
                return;
            }
            script_host::state& host = *state.host;
            lua_behavior* previous = host.running;
            host.running = this;
            const std::vector<sol::object> args{
                state.self, scripting::from_json_text(host.lua, saved), sol::make_object(host.lua, game_version)};
            std::string error;
            const bool succeeded = host.call_function(hook, args, error);
            host.running = previous;
            if (!succeeded)
            {
                script_host::state::fail(*this, "on_load", error);
            }
        });
}

void runtime::scripting::bind_saves(script_host::state& host)
{
    script_host::state* owner = &host;
    sol::state& lua = host.lua;
    sol::table saves = lua.create_named_table("saves");
    saves["save"] = [owner](const std::string& slot)
    {
        check_slot(slot);
        return saves_of(*owner).save(slot);
    };
    saves["load"] = [owner](const std::string& slot)
    {
        check_slot(slot);
        return saves_of(*owner).load(slot);
    };
    saves["exists"] = [owner](const std::string& slot)
    {
        check_slot(slot);
        return saves_of(*owner).exists(slot);
    };
    saves["remove"] = [owner](const std::string& slot)
    {
        check_slot(slot);
        return saves_of(*owner).remove(slot);
    };
    saves["list"] = [owner](sol::this_state state)
    {
        sol::state_view view{state};
        sol::table names = view.create_table();
        for (const std::string& slot : saves_of(*owner).slots())
        {
            names.add(slot);
        }
        return names;
    };
    saves["busy"] = [owner]() { return saves_of(*owner).busy(); };
    saves["game_version"] = [owner]() { return saves_of(*owner).game_version(); };
    saves["set_game_version"] = [owner](std::int64_t version) { saves_of(*owner).set_game_version(version); };

    if (host.events != nullptr)
    {
        host.bus_subscriptions.push_back(host.events->subscribe<save_finished>(
            [owner](const save_finished& result)
            {
                const char* name = result.operation == save_operation::save ? "save_written" : "save_loaded";
                const auto found = owner->listeners.find(std::string_view{name});
                if (found == owner->listeners.end() || found->second.empty())
                {
                    return;
                }
                sol::table payload = owner->lua.create_table();
                payload["slot"] = result.slot;
                payload["ok"] = result.ok;
                if (!result.ok)
                {
                    payload["error"] = result.error;
                }
                owner->emit(name, payload);
            }));
    }
}
