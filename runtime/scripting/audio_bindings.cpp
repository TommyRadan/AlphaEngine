// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file audio_bindings.cpp
 * @brief The @c audio table: the mixer's buses, their volume and mute,
 *        ducking rules, snapshots and saving the bus volumes to the user's
 *        settings (runtime/scripting/lua_behavior.hpp lists the API).
 */

#define LOG_CATEGORY "script"

#include <runtime/scripting/lua_state.hpp>

#include <string>
#include <utility>

#include <core/audio/audio.hpp>
#include <runtime/engine_services.hpp>
#include <runtime/engine_settings.hpp>

namespace
{
    using runtime::scripting::raise;

    // A bus as a script holds it: the mixer and the bus's id.
    struct bus_ref
    {
        core::audio* mixer{nullptr};
        core::audio_bus_id id{core::audio_buses::none};
    };

    core::audio& mixer_of(const runtime::script_host::state& host)
    {
        if (host.services == nullptr || host.services->audio == nullptr)
        {
            raise("there is no audio mixer");
        }
        return *host.services->audio;
    }

    core::audio_bus_id bus_named(const core::audio& mixer, const std::string& name)
    {
        const core::audio_bus_id bus = mixer.find_bus(name);
        if (bus == core::audio_buses::none)
        {
            raise("no mixer bus '" + name + "'");
        }
        return bus;
    }

    // A ducking rule's number from @p rule's key @p key, @p fallback when it has none.
    float number_of(const sol::table& rule, const char* key, float fallback)
    {
        const sol::optional<double> value = rule[key];
        return value ? static_cast<float>(*value) : fallback;
    }

    void bind_bus(sol::table& types)
    {
        sol::usertype<bus_ref> type = types.new_usertype<bus_ref>("audio_bus", sol::no_constructor);
        type["name"] =
            sol::readonly_property([](const bus_ref& self) { return std::string{self.mixer->bus_name(self.id)}; });
        type["parent"] = sol::readonly_property(
            [](const bus_ref& self) -> sol::optional<std::string>
            {
                const core::audio_bus_id parent = self.mixer->bus_parent(self.id);
                if (parent == core::audio_buses::none)
                {
                    return sol::nullopt;
                }
                return std::string{self.mixer->bus_name(parent)};
            });
        type["volume"] =
            sol::property([](const bus_ref& self) { return self.mixer->bus_volume(self.id); },
                          [](const bus_ref& self, float volume) { self.mixer->set_bus_volume(self.id, volume); });
        type["muted"] =
            sol::property([](const bus_ref& self) { return self.mixer->bus_muted(self.id); },
                          [](const bus_ref& self, bool muted) { self.mixer->set_bus_muted(self.id, muted); });
        type["level"] = sol::readonly_property([](const bus_ref& self) { return self.mixer->bus_level(self.id); });
        type["duck_gain"] =
            sol::readonly_property([](const bus_ref& self) { return self.mixer->bus_duck_gain(self.id); });
        type[sol::meta_function::equal_to] = [](const bus_ref& a, const bus_ref& b) { return a.id == b.id; };
        type[sol::meta_function::to_string] = [](const bus_ref& self)
        { return "audio bus '" + std::string{self.mixer->bus_name(self.id)} + "'"; };
    }
} // namespace

void runtime::scripting::bind_audio(script_host::state& host)
{
    script_host::state* owner = &host;
    sol::state& lua = host.lua;
    sol::table types = lua.registry()["alphaengine.script_types"];
    bind_bus(types);

    sol::table audio = lua.create_named_table("audio");
    audio["bus"] = [owner](const std::string& name) -> sol::optional<bus_ref>
    {
        core::audio& mixer = mixer_of(*owner);
        const core::audio_bus_id bus = mixer.find_bus(name);
        if (bus == core::audio_buses::none)
        {
            return sol::nullopt;
        }
        return bus_ref{&mixer, bus};
    };
    audio["add_bus"] = [owner](const std::string& name, sol::optional<std::string> parent)
    {
        core::audio& mixer = mixer_of(*owner);
        const core::audio_bus_id parent_bus = parent ? bus_named(mixer, *parent) : core::audio_buses::master;
        const core::audio_bus_id bus = mixer.add_bus(name, parent_bus);
        if (bus == core::audio_buses::none)
        {
            raise("cannot add the mixer bus '" + name + "' (an empty or taken name, or no bus left)");
        }
        return bus_ref{&mixer, bus};
    };
    audio["duck"] = [owner](const sol::table& rule)
    {
        core::audio& mixer = mixer_of(*owner);
        core::audio_duck_params params;
        const sol::optional<std::string> target = rule["target"];
        const sol::optional<std::string> trigger = rule["trigger"];
        if (!target || !trigger)
        {
            raise("a ducking rule names its target and trigger buses");
        }
        params.target = bus_named(mixer, *target);
        params.trigger = bus_named(mixer, *trigger);
        params.amount_db = number_of(rule, "amount_db", params.amount_db);
        params.threshold_db = number_of(rule, "threshold_db", params.threshold_db);
        params.attack = number_of(rule, "attack", params.attack);
        params.release = number_of(rule, "release", params.release);
        const core::audio_duck_id id = mixer.add_duck(params);
        if (id == 0)
        {
            raise("cannot add the ducking rule (the same bus twice, or no rule left)");
        }
        return id;
    };
    audio["remove_duck"] = [owner](core::audio_duck_id id) { mixer_of(*owner).remove_duck(id); };
    audio["define_snapshot"] = [owner](const std::string& name, const sol::table& buses)
    {
        core::audio& mixer = mixer_of(*owner);
        core::audio_snapshot snapshot;
        for (const auto& [key, value] : buses)
        {
            if (!key.is<std::string>())
            {
                raise("a snapshot is a table of bus names");
            }
            core::audio_snapshot::bus_state state;
            state.bus = bus_named(mixer, key.as<std::string>());
            if (value.is<double>())
            {
                state.volume = static_cast<float>(value.as<double>());
            }
            else if (value.is<sol::table>())
            {
                const sol::table entry = value.as<sol::table>();
                state.volume = entry.get_or("volume", 1.0f);
                state.muted = entry.get_or("muted", false);
            }
            else
            {
                raise("a snapshot gives each bus a volume, or a table with volume and muted");
            }
            snapshot.buses.push_back(state);
        }
        mixer.define_snapshot(name, std::move(snapshot));
    };
    audio["apply_snapshot"] = [owner](const std::string& name, sol::optional<double> seconds)
    { return mixer_of(*owner).apply_snapshot(name, seconds.value_or(0.0)); };
    audio["blending"] = [owner] { return mixer_of(*owner).snapshot_blending(); };
    audio["save_settings"] = [owner]
    {
        core::audio& mixer = mixer_of(*owner);
        if (owner->services->settings == nullptr)
        {
            return false;
        }
        return runtime::save_audio_settings(*owner->services->settings, mixer);
    };
}
