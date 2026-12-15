// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file settings_bindings.cpp
 * @brief The @c settings table: the engine's settings read, changed and
 *        saved to the user's settings file by key (runtime/scripting/lua_behavior.hpp
 *        lists the API).
 */

#define LOG_CATEGORY "script"

#include <runtime/scripting/lua_state.hpp>
#include <runtime/scripting/settings_bindings.hpp>

#include <array>
#include <cmath>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>

#include <nlohmann/json.hpp>

#include <core/log.hpp>
#include <core/os/os.hpp>
#include <core/settings.hpp>
#include <core/settings_registry.hpp>
#include <runtime/engine_services.hpp>
#include <runtime/engine_settings.hpp>

namespace
{
    using runtime::scripting::raise;

    // The sections a script reaches: what a game's options screen offers a player. The rest (the diagnostics' files
    // and frame limit, the scripts' own limits, the content root, the network key, ...) stay out of the sandbox's
    // reach, read or written.
    constexpr std::array<std::string_view, 7> k_script_sections{
        "audio", "graphics", "localization", "post", "shadows", "ui", "window"};

    // The developer's switches of those sections, which an options screen does not offer: the device and its
    // debugging, the path tracer, the debug views and the headless and threading switches.
    constexpr std::array<std::string_view, 17> k_hidden_fields{
        "graphics.backend",
        "graphics.d3d12_adapter",
        "graphics.d3d12_debug_layer",
        "graphics.webgpu_limits",
        "graphics.ground_grid",
        "graphics.distance_field_debug",
        "graphics.surface_cache_debug",
        "graphics.variable_rate_shading_overlay",
        "graphics.surface_target",
        "graphics.path_tracer",
        "graphics.path_tracer_traversal",
        "graphics.path_tracer_map_array",
        "graphics.screen_probes_distance_field",
        "graphics.headless_frame_rate",
        "graphics.parallel_draw_threshold",
        "graphics.split_submit",
        "graphics.async_compute",
    };

} // namespace

std::span<const std::string_view> runtime::scripting::script_hidden_settings()
{
    return k_hidden_fields;
}

namespace
{
    bool hidden_field(std::string_view key)
    {
        for (const std::string_view name : k_hidden_fields)
        {
            if (name == key)
            {
                return true;
            }
        }
        return false;
    }

    bool script_section(std::string_view section)
    {
        for (const std::string_view name : k_script_sections)
        {
            if (name == section)
            {
                return true;
            }
        }
        return false;
    }

    std::string script_sections()
    {
        std::string names;
        for (const std::string_view name : k_script_sections)
        {
            names += names.empty() ? "" : ", ";
            names += name;
        }
        return names;
    }

    // A registry over the engine's own settings, and the keys a script set, by section, which a save writes.
    struct settings_api
    {
        runtime::engine_settings* settings{nullptr};
        core::settings_registry registry;
        std::map<std::string, std::set<std::string>, std::less<>> changed;
    };

    sol::object to_lua(const sol::state_view& lua, const nlohmann::json& value)
    {
        if (value.is_boolean())
        {
            return sol::make_object(lua, value.get<bool>());
        }
        if (value.is_number_unsigned())
        {
            return sol::make_object(lua, value.get<std::uint64_t>());
        }
        if (value.is_number())
        {
            return sol::make_object(lua, value.get<double>());
        }
        if (value.is_string())
        {
            return sol::make_object(lua, value.get<std::string>());
        }
        return sol::make_object(lua, sol::lua_nil);
    }

    nlohmann::json from_lua(const std::string& key, const sol::object& value)
    {
        switch (value.get_type())
        {
        case sol::type::boolean:
            return value.as<bool>();
        case sol::type::number:
            // A whole number that is not negative reads as an unsigned integer, which a count field takes.
            if (const double number = value.as<double>();
                number >= 0.0 && number <= 9007199254740992.0 && std::floor(number) == number)
            {
                return static_cast<std::uint64_t>(number);
            }
            return value.as<double>();
        case sol::type::string:
            return value.as<std::string>();
        default:
            raise("settings.set('" + key + "'): a setting is a boolean, a number or a string");
        }
    }
} // namespace

void runtime::scripting::bind_settings(script_host::state& host)
{
    if (host.services == nullptr || host.services->settings == nullptr)
    {
        return;
    }
    auto api = std::make_shared<settings_api>();
    api->settings = host.services->settings;
    runtime::register_engine_settings(api->registry, *api->settings);

    sol::table table = host.lua.create_named_table("settings");
    // The key's value, an error unless it names a field of a section scripts reach.
    const auto reach = [api](const char* call, const std::string& key)
    {
        const std::size_t dot = key.find('.');
        if (dot == std::string::npos || !script_section(std::string_view{key}.substr(0, dot)) || hidden_field(key))
        {
            raise(std::string{"settings."} + call + ": '" + key + "' is no setting scripts reach (those of " +
                  script_sections() + ", but for the developer's switches)");
        }
        std::optional<nlohmann::json> value = api->registry.value(key);
        if (!value)
        {
            raise(std::string{"settings."} + call + ": '" + key + "' names no setting; a key is \"<section>.<field>\"");
        }
        return *value;
    };
    table["get"] = [reach](const std::string& key, sol::this_state state)
    { return to_lua(sol::state_view{state}, reach("get", key)); };
    table["set"] = [api, reach](const std::string& key, const sol::object& value)
    {
        reach("set", key);
        if (!api->registry.set_value(key, from_lua(key, value)))
        {
            return false;
        }
        const std::size_t dot = key.find('.');
        api->changed[key.substr(0, dot)].insert(key.substr(dot + 1));
        return true;
    };
    table["save"] = [api](const std::string& section)
    {
        if (!script_section(section))
        {
            raise("settings.save: '" + section + "' is no section scripts reach (" + script_sections() + ")");
        }
        const auto found = api->changed.find(section);
        if (found == api->changed.end() || found->second.empty())
        {
            return true;
        }
        if (api->settings->settings_file.empty())
        {
            LOG_WRN("settings: there is no settings file to save the %s settings to", section.c_str());
            return false;
        }
        nlohmann::json values = nlohmann::json::object();
        for (const std::string& field : found->second)
        {
            std::string key = section;
            key += '.';
            key += field;
            values[field] = *api->registry.value(key);
        }
        std::string error;
        if (!core::write_settings_section(api->settings->settings_file, section, values, &error))
        {
            LOG_WRN("settings: could not save the %s settings: %s", section.c_str(), error.c_str());
            return false;
        }
        LOG_INF("settings: saved the %s settings to %s",
                section.c_str(),
                core::os::path_to_utf8(api->settings->settings_file).c_str());
        return true;
    };
}
