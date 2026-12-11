// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file audio_bindings.cpp
 * @brief The @c audio table: the mixer's buses, their volume, mute and
 *        effects, ducking rules, snapshots, how spatial voices are placed
 *        and saving the audio settings to the user's settings file
 *        (runtime/scripting/lua_behavior.hpp lists the API).
 */

#define LOG_CATEGORY "script"

#include <runtime/scripting/lua_state.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <assets/sound_container.hpp>
#include <core/audio/audio.hpp>
#include <core/audio/audio_convolution.hpp>
#include <core/audio/audio_graph_voice.hpp>
#include <core/audio/audio_hrtf.hpp>
#include <core/math/dvec3.hpp>
#include <core/os/os.hpp>
#include <platform/audio_device.hpp>
#include <runtime/audio_middleware.hpp>
#include <runtime/dialogue.hpp>
#include <runtime/engine_services.hpp>
#include <runtime/engine_settings.hpp>
#include <runtime/music_player.hpp>
#include <runtime/scene_assets.hpp>
#include <runtime/sound_player.hpp>

namespace
{
    using runtime::scripting::raise;

    // A bus as a script holds it: the mixer and the bus's id.
    struct bus_ref
    {
        core::audio* mixer{nullptr};
        core::audio_bus_id id{core::audio_buses::none};
    };

    // A play of a sound container as a script holds it: the player and the instance.
    struct sound_ref
    {
        runtime::sound_player* player{nullptr};
        runtime::sound_instance_id id;
    };

    // A graph voice as a script holds it: the mixer, the voice and the program it plays, whose names it looks up.
    struct graph_voice_ref
    {
        core::audio* mixer{nullptr};
        core::audio_voice_id voice;
        std::shared_ptr<const core::audio_graph_program> program;
    };

    // An effect as a script holds it: the mixer and the effect's id.
    struct effect_ref
    {
        core::audio* mixer{nullptr};
        core::audio_effect_id id{0};
    };

    /**
     * @brief Registers the script type @p Ref, which scripts cannot construct, under @p name.
     *
     * The name reaches sol2 as a pointer rather than as a string literal's
     * array: sol2 instantiates its field setter once per literal length, GCC's
     * identical code folding merges the instantiations of the two reference
     * types, whose code is the same, and its array-bounds check then reports a
     * write past the shorter literal.
     */
    template<typename Ref>
    sol::usertype<Ref> new_ref_type(sol::table& types, const char* name)
    {
        return types.new_usertype<Ref>(name, sol::no_constructor);
    }

    // An effect parameter a script reads and writes by name.
    struct effect_field
    {
        std::string_view name;
        float core::audio_effect_params::*field;
    };

    constexpr std::array<effect_field, 17> k_effect_fields{{
        {"frequency", &core::audio_effect_params::frequency},
        {"q", &core::audio_effect_params::q},
        {"gain_db", &core::audio_effect_params::gain_db},
        {"threshold_db", &core::audio_effect_params::threshold_db},
        {"ratio", &core::audio_effect_params::ratio},
        {"attack", &core::audio_effect_params::attack},
        {"release", &core::audio_effect_params::release},
        {"makeup_db", &core::audio_effect_params::makeup_db},
        {"time", &core::audio_effect_params::time},
        {"feedback", &core::audio_effect_params::feedback},
        {"room_size", &core::audio_effect_params::room_size},
        {"damping", &core::audio_effect_params::damping},
        {"mix", &core::audio_effect_params::mix},
        {"pre_delay", &core::audio_effect_params::pre_delay},
        {"dry_gain", &core::audio_effect_params::dry_gain},
        {"wet_gain", &core::audio_effect_params::wet_gain},
        {"second_wet_gain", &core::audio_effect_params::second_wet_gain},
    }};

    // A convolution's impulse response a script names by path.
    struct response_field
    {
        std::string_view name;
        std::shared_ptr<const core::audio_impulse_response> core::audio_effect_params::*field;
    };

    constexpr std::array<response_field, 2> k_response_fields{{
        {"response", &core::audio_effect_params::response},
        {"second_response", &core::audio_effect_params::second_response},
    }};

    // The response at @p path, loaded through @p mixer; an error when it does not load. An empty path is none.
    std::shared_ptr<const core::audio_impulse_response> response_at(core::audio& mixer, const std::string& path)
    {
        if (path.empty())
        {
            return nullptr;
        }
        std::shared_ptr<const core::audio_impulse_response> response =
            mixer.load_impulse_response(core::os::utf8_path(path));
        if (response == nullptr)
        {
            raise("'" + path + "' is no impulse response");
        }
        return response;
    }

    // The path a script names response @p response by; empty for none.
    std::string path_of(const std::shared_ptr<const core::audio_impulse_response>& response)
    {
        return response != nullptr ? runtime::file_reference(response->key) : std::string{};
    }

    core::audio& mixer_of(const runtime::script_host::state& host)
    {
        if (host.services == nullptr || host.services->audio == nullptr)
        {
            raise("there is no audio mixer");
        }
        return *host.services->audio;
    }

    runtime::sound_player& sounds_of(const runtime::script_host::state& host)
    {
        if (host.services == nullptr || host.services->sounds == nullptr)
        {
            raise("there is no sound player");
        }
        return *host.services->sounds;
    }

    void bind_sound(sol::table& types)
    {
        sol::usertype<sound_ref> type = new_ref_type<sound_ref>(types, "sound_instance");
        type["playing"] =
            sol::readonly_property([](const sound_ref& self) { return self.player->is_playing(self.id); });
        type["stop"] = [](const sound_ref& self) { self.player->stop(self.id); };
        type["set_parameter"] = [](const sound_ref& self, const std::string& name, float value)
        { self.player->set_parameter(self.id, name, value); };
        type["parameter"] = [](const sound_ref& self, const std::string& name)
        { return self.player->parameter(self.id, name); };
        type["set_switch"] = [](const sound_ref& self, const std::string& name, const std::string& value)
        { self.player->set_switch(self.id, name, value); };
        type["set_position"] = [](const sound_ref& self, const core::math::dvec3& position)
        { self.player->set_position(self.id, position); };
        type["set_gain"] = [](const sound_ref& self, float gain) { self.player->set_gain(self.id, gain); };
        type["voices"] =
            sol::readonly_property([](const sound_ref& self) { return self.player->voices(self.id).size(); });
    }

    void bind_graph_voice(sol::table& types)
    {
        sol::usertype<graph_voice_ref> type = new_ref_type<graph_voice_ref>(types, "graph_voice");
        type["playing"] =
            sol::readonly_property([](const graph_voice_ref& self) { return self.mixer->is_playing(self.voice); });
        type["stop"] = [](const graph_voice_ref& self) { self.mixer->stop(self.voice); };
        type["set_parameter"] = [](const graph_voice_ref& self, const std::string& name, float value)
        {
            const int index = self.program->parameter_index(name);
            if (index < 0)
            {
                raise("the audio graph has no parameter '" + name + "'");
            }
            self.mixer->set_graph_parameter(self.voice, static_cast<std::size_t>(index), value);
        };
        type["trigger"] = [](const graph_voice_ref& self, const std::string& name)
        {
            const int index = self.program->trigger_index(name);
            if (index < 0)
            {
                raise("the audio graph has no trigger '" + name + "'");
            }
            self.mixer->fire_graph_trigger(self.voice, static_cast<std::size_t>(index));
        };
        type["set_position"] = [](const graph_voice_ref& self, const core::math::dvec3& position)
        { self.mixer->set_position(self.voice, self.mixer->local_position(position)); };
        type["set_gain"] = [](const graph_voice_ref& self, float gain) { self.mixer->set_gain(self.voice, gain); };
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

    const core::audio_effect_params& params_of(const effect_ref& self)
    {
        const core::audio_effect_params* params = self.mixer->effect_params(self.id);
        if (params == nullptr)
        {
            raise("the audio effect was removed");
        }
        return *params;
    }

    // An effect's parameters from a script's table: its type by name, and
    // any of the parameters by name over their defaults.
    core::audio_effect_params effect_params_from(core::audio& mixer, const sol::table& table)
    {
        core::audio_effect_params params;
        const sol::optional<std::string> type = table["type"];
        const std::optional<core::audio_effect_type> parsed =
            type ? core::audio_effect_type_from_string(*type) : std::nullopt;
        if (!parsed)
        {
            raise("an audio effect names its type: eq, low_pass, high_pass, compressor, limiter, delay, reverb or "
                  "convolution");
        }
        params.type = *parsed;
        for (const auto& [key, value] : table)
        {
            if (!key.is<std::string>())
            {
                raise("an audio effect's parameters are named");
            }
            const std::string name = key.as<std::string>();
            if (name == "type")
            {
                continue;
            }
            const auto response = std::find_if(k_response_fields.begin(),
                                               k_response_fields.end(),
                                               [&name](const response_field& field) { return field.name == name; });
            if (response != k_response_fields.end())
            {
                if (!value.is<std::string>())
                {
                    raise("the audio effect parameter '" + name + "' is a path");
                }
                params.*(response->field) = response_at(mixer, value.as<std::string>());
                continue;
            }
            const auto found = std::find_if(k_effect_fields.begin(),
                                            k_effect_fields.end(),
                                            [&name](const effect_field& field) { return field.name == name; });
            if (found == k_effect_fields.end())
            {
                raise("an audio effect has no parameter '" + name + "'");
            }
            if (!value.is<double>())
            {
                raise("the audio effect parameter '" + name + "' is a number");
            }
            params.*(found->field) = static_cast<float>(value.as<double>());
        }
        return params;
    }

    // Binds parameter @p Index of k_effect_fields as a property of @p type.
    template<std::size_t Index>
    void bind_effect_field(sol::usertype<effect_ref>& type)
    {
        type[k_effect_fields[Index].name] =
            sol::property([](const effect_ref& self) { return params_of(self).*(k_effect_fields[Index].field); },
                          [](const effect_ref& self, float value)
                          {
                              core::audio_effect_params params = params_of(self);
                              params.*(k_effect_fields[Index].field) = value;
                              self.mixer->set_effect_params(self.id, params);
                          });
    }

    template<std::size_t... Indices>
    void bind_effect_fields(sol::usertype<effect_ref>& type, std::index_sequence<Indices...>)
    {
        (bind_effect_field<Indices>(type), ...);
    }

    void bind_effect(sol::table& types)
    {
        sol::usertype<effect_ref> type = new_ref_type<effect_ref>(types, "audio_effect");
        type["type"] =
            sol::readonly_property([](const effect_ref& self) { return std::string{to_string(params_of(self).type)}; });
        type["bus"] = sol::readonly_property(
            [](const effect_ref& self)
            {
                const core::audio_bus_id bus = self.mixer->effect_bus(self.id);
                if (bus == core::audio_buses::none)
                {
                    raise("the audio effect was removed");
                }
                return std::string{self.mixer->bus_name(bus)};
            });
        type["removed"] = sol::readonly_property([](const effect_ref& self)
                                                 { return self.mixer->effect_params(self.id) == nullptr; });
        bind_effect_fields(type, std::make_index_sequence<k_effect_fields.size()>{});
        for (const response_field& field : k_response_fields)
        {
            const auto member = field.field;
            type[field.name] =
                sol::property([member](const effect_ref& self) { return path_of(params_of(self).*member); },
                              [member](const effect_ref& self, const std::string& path)
                              {
                                  core::audio_effect_params params = params_of(self);
                                  params.*member = response_at(*self.mixer, path);
                                  self.mixer->set_effect_params(self.id, params);
                              });
        }
        type["remove"] = [](const effect_ref& self) { self.mixer->remove_effect(self.id); };
        type[sol::meta_function::equal_to] = [](const effect_ref& a, const effect_ref& b) { return a.id == b.id; };
        type[sol::meta_function::to_string] = [](const effect_ref& self)
        {
            const core::audio_effect_params* params = self.mixer->effect_params(self.id);
            return params == nullptr ? std::string{"removed audio effect"}
                                     : "audio effect '" + std::string{to_string(params->type)} + "'";
        };
    }

    void bind_bus(sol::table& types)
    {
        sol::usertype<bus_ref> type = new_ref_type<bus_ref>(types, "audio_bus");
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
        type["add_effect"] = [](const bus_ref& self, const sol::table& params)
        {
            const core::audio_effect_id id = self.mixer->add_effect(self.id, effect_params_from(*self.mixer, params));
            if (id == 0)
            {
                raise("the mixer bus '" + std::string{self.mixer->bus_name(self.id)} + "' has no room for an effect");
            }
            return effect_ref{self.mixer, id};
        };
        type["effects"] = [](const bus_ref& self)
        {
            std::vector<effect_ref> effects;
            for (const core::audio_effect_id id : self.mixer->bus_effects(self.id))
            {
                effects.push_back(effect_ref{self.mixer, id});
            }
            return sol::as_table(std::move(effects));
        };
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
    bind_effect(types);
    bind_bus(types);
    bind_sound(types);
    bind_graph_voice(types);

    sol::table audio = lua.create_named_table("audio");
    // Whether the output plays; in a browser, false until the first click, key or touch ("audio_unlocked").
    audio["unlocked"] = [] { return platform::audio_output_unlocked(); };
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
    audio["spatialization"] = [owner] { return std::string{core::to_string(mixer_of(*owner).spatialization())}; };
    audio["set_spatialization"] = [owner](const std::string& name)
    {
        const std::optional<core::audio_spatialization> mode = core::audio_spatialization_from_string(name);
        if (!mode)
        {
            raise("'" + name + "' is no audio spatialization (panning or hrtf)");
        }
        mixer_of(*owner).set_spatialization(*mode);
    };
    audio["binaural_voices"] = [owner] { return mixer_of(*owner).binaural_voice_count(); };
    audio["speakers"] = [owner] { return std::string{core::to_string(mixer_of(*owner).speakers())}; };
    audio["channels"] = [owner] { return mixer_of(*owner).channels(); };
    audio["output_channels"] = [owner] { return mixer_of(*owner).output_channels(); };
    audio["define_concurrency"] =
        [owner](const std::string& name, std::uint32_t max_voices, sol::optional<std::string> rule_name)
    {
        core::audio_concurrency rule;
        rule.max_voices = max_voices;
        if (rule_name)
        {
            const std::optional<core::audio_limit_rule> parsed = core::audio_limit_rule_from_string(*rule_name);
            if (!parsed)
            {
                raise("'" + *rule_name +
                      "' is no concurrency rule (oldest, quietest, farthest, lowest_priority or refuse)");
            }
            rule.rule = *parsed;
        }
        if (name.empty())
        {
            raise("a concurrency group needs a name");
        }
        mixer_of(*owner).define_concurrency(name, rule);
    };
    audio["play_sound"] = [owner](const std::string& reference,
                                  sol::optional<sol::table> options) -> sol::optional<sound_ref>
    {
        runtime::sound_player& player = sounds_of(*owner);
        core::audio& mixer = mixer_of(*owner);
        const std::shared_ptr<const assets::sound_container> sound = player.load(reference);
        if (sound == nullptr)
        {
            raise("'" + reference + "' is no sound container");
        }
        core::audio_play_params params;
        runtime::sound_controls controls;
        if (options)
        {
            const sol::table& table = *options;
            if (const auto position = table.get<sol::optional<core::math::dvec3>>("position"))
            {
                params.spatial = true;
                params.position = mixer.local_position(*position);
            }
            params.gain = table.get_or("gain", 1.0f);
            params.pitch = table.get_or("pitch", 1.0f);
            params.unscaled = table.get_or("unscaled", false);
            params.min_distance = table.get_or("min_distance", params.min_distance);
            params.max_distance = table.get_or("max_distance", params.max_distance);
            params.priority = static_cast<std::uint8_t>(std::clamp(table.get_or("priority", 128), 0, 255));
            if (const auto bus = table.get<sol::optional<std::string>>("bus"))
            {
                params.bus = bus_named(mixer, *bus);
            }
            if (const auto parameters = table.get<sol::optional<sol::table>>("parameters"))
            {
                for (const auto& [name, value] : *parameters)
                {
                    controls.parameters[name.as<std::string>()] = value.as<float>();
                }
            }
            if (const auto switches = table.get<sol::optional<sol::table>>("switches"))
            {
                for (const auto& [name, value] : *switches)
                {
                    controls.switches[name.as<std::string>()] = value.as<std::string>();
                }
            }
        }
        const runtime::sound_instance_id id = player.play(sound, params, controls);
        if (!id.valid())
        {
            return sol::nullopt;
        }
        return sound_ref{&player, id};
    };
    audio["play_graph"] = [owner](const std::string& reference,
                                  sol::optional<sol::table> options) -> sol::optional<graph_voice_ref>
    {
        runtime::sound_player& player = sounds_of(*owner);
        core::audio& mixer = mixer_of(*owner);
        const std::shared_ptr<const core::audio_graph_program> program = player.load_graph(reference);
        if (program == nullptr)
        {
            raise("'" + reference + "' is no audio graph");
        }
        core::audio_play_params params;
        params.graph = player.instantiate_graph(program);
        if (options)
        {
            const sol::table& table = *options;
            if (const auto position = table.get<sol::optional<core::math::dvec3>>("position"))
            {
                params.spatial = true;
                params.position = mixer.local_position(*position);
            }
            params.gain = table.get_or("gain", 1.0f);
            params.unscaled = table.get_or("unscaled", false);
            params.min_distance = table.get_or("min_distance", params.min_distance);
            params.max_distance = table.get_or("max_distance", params.max_distance);
            params.priority = static_cast<std::uint8_t>(std::clamp(table.get_or("priority", 128), 0, 255));
            if (const auto bus = table.get<sol::optional<std::string>>("bus"))
            {
                params.bus = bus_named(mixer, *bus);
            }
            if (const auto duration = table.get<sol::optional<double>>("duration"); duration && *duration > 0.0)
            {
                params.stop_frame =
                    mixer.mix_frame() +
                    static_cast<std::uint64_t>(*duration * static_cast<double>(core::audio::k_mixer_sample_rate));
            }
            if (const auto parameters = table.get<sol::optional<sol::table>>("parameters"))
            {
                for (const auto& [name, value] : *parameters)
                {
                    const std::string key = name.as<std::string>();
                    const int index = program->parameter_index(key);
                    if (index < 0)
                    {
                        raise(std::string{"the audio graph '"}
                                  .append(reference)
                                  .append("' has no parameter '")
                                  .append(key)
                                  .append("'"));
                    }
                    params.graph->set_parameter(static_cast<std::size_t>(index), value.as<float>());
                }
            }
        }
        const core::audio_voice_id voice = mixer.play(params);
        if (!voice.valid())
        {
            return sol::nullopt;
        }
        return graph_voice_ref{&mixer, voice, program};
    };
    // Interactive music (runtime/music_player.hpp).
    const auto music_of = [owner]() -> runtime::music_player&
    {
        if (owner->services == nullptr || owner->services->music == nullptr)
        {
            raise("there is no music player");
        }
        return *owner->services->music;
    };
    sol::table music = lua.create_named_table("music");
    music["play"] = [music_of](const std::string& reference, const std::string& state)
    {
        runtime::music_player& player = music_of();
        return player.play(player.load(reference), state);
    };
    music["set_state"] = [music_of](const std::string& state) { return music_of().set_state(state); };
    music["state"] = [music_of] { return music_of().state(); };
    music["playing"] = [music_of] { return music_of().is_playing(); };
    music["stop"] = [music_of](sol::optional<double> fade) { music_of().stop(fade.value_or(0.0)); };
    music["set_parameter"] = [music_of](const std::string& name, float value)
    { music_of().set_parameter(name, value); };
    music["parameter"] = [music_of](const std::string& name) { return music_of().parameter(name); };
    music["stinger"] = [music_of](const std::string& name) -> sol::optional<std::uint64_t>
    {
        const std::uint64_t frame = music_of().play_stinger(name);
        if (frame == 0)
        {
            return sol::nullopt;
        }
        return frame;
    };
    music["beat_frames"] = [music_of] { return music_of().beat_frames(); };
    music["frame"] = [owner] { return mixer_of(*owner).mix_frame(); };
    // Spoken lines (runtime/dialogue.hpp).
    const auto dialogue_of = [owner]() -> runtime::dialogue_system&
    {
        if (owner->services == nullptr || owner->services->dialogue == nullptr)
        {
            raise("there is no dialogue system");
        }
        return *owner->services->dialogue;
    };
    sol::table dialogue = lua.create_named_table("dialogue");
    dialogue["say"] = [dialogue_of](const std::string& id,
                                    sol::optional<sol::table> options) -> sol::optional<std::uint64_t>
    {
        runtime::dialogue_say_options say;
        if (options.has_value())
        {
            const sol::table& table = *options;
            if (const auto speaker = table.get<sol::optional<runtime::scripting::node_ref>>("node"))
            {
                say.speaker = &speaker->resolve();
            }
            say.channel = table.get_or("channel", std::string{});
            say.gain = table.get_or("gain", say.gain);
            say.min_distance = table.get_or("min_distance", say.min_distance);
            say.max_distance = table.get_or("max_distance", say.max_distance);
        }
        const std::uint64_t handle = dialogue_of().say(id, say);
        if (handle == 0)
        {
            return sol::nullopt;
        }
        return handle;
    };
    dialogue["stop"] = [dialogue_of](sol::optional<std::string> channel)
    {
        if (channel.has_value())
        {
            dialogue_of().stop(*channel);
        }
        else
        {
            dialogue_of().stop_all();
        }
    };
    dialogue["current"] = [dialogue_of](const sol::optional<std::string>& channel) -> sol::optional<std::string>
    {
        std::string line = dialogue_of().current(channel.value_or("main"));
        if (line.empty())
        {
            return sol::nullopt;
        }
        return line;
    };
    dialogue["queued"] = [dialogue_of](const sol::optional<std::string>& channel)
    { return dialogue_of().queued(channel.value_or("main")); };
    audio["set_switch"] = [owner](const std::string& name, const std::string& value)
    { sounds_of(*owner).set_global_switch(name, value); };
    audio["switch"] = [owner](const std::string& name) { return sounds_of(*owner).global_switch(name); };
    audio["voice_counts"] = [owner](sol::this_state state)
    {
        const core::audio_voice_counts counts = mixer_of(*owner).voice_counts();
        sol::state_view view{state};
        sol::table result = view.create_table();
        result["real"] = counts.real;
        result["virtual"] = counts.virtualized;
        return result;
    };
    audio["max_voices"] = [owner] { return mixer_of(*owner).max_voices(); };
    audio["set_max_voices"] = [owner](std::size_t count) { mixer_of(*owner).set_max_voices(count); };
    audio["save_settings"] = [owner]
    {
        core::audio& mixer = mixer_of(*owner);
        if (owner->services->settings == nullptr)
        {
            return false;
        }
        return runtime::save_audio_settings(*owner->services->settings, mixer);
    };

    // The audio middleware playing in place of the mixer (runtime/audio_middleware.hpp), when one is.
    const auto middleware_of = [owner]() -> runtime::audio_middleware*
    { return owner->services != nullptr ? owner->services->audio_middleware : nullptr; };
    audio["middleware"] = [middleware_of](sol::this_state state)
    {
        runtime::audio_middleware* middleware = middleware_of();
        sol::state_view view{state};
        return middleware != nullptr ? sol::make_object(view, std::string{middleware->name()})
                                     : sol::make_object(view, sol::lua_nil);
    };
    audio["load_bank"] = [middleware_of](const std::string& path)
    {
        runtime::audio_middleware* middleware = middleware_of();
        if (middleware == nullptr)
        {
            raise("there is no audio middleware to load the bank '" + path + "'");
        }
        return middleware->load_bank(path);
    };
    audio["unload_bank"] = [middleware_of](const std::string& path)
    {
        if (runtime::audio_middleware* middleware = middleware_of())
        {
            middleware->unload_bank(path);
        }
    };
    audio["set_parameter"] = [middleware_of](const std::string& name, float value)
    {
        if (runtime::audio_middleware* middleware = middleware_of())
        {
            middleware->set_global_parameter(name, value);
        }
    };
}
