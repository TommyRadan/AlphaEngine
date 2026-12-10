// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file event_bindings.cpp
 * @brief The @c events table: engine and custom events for scripts, and
 *        the @c engine table's @c quit (runtime/scripting/lua_behavior.hpp
 *        lists the API).
 *
 * A script subscribes a function to an event by name from one of its hooks;
 * the subscription belongs to that behaviour and goes with its script. The
 * engine events come from the engine's event bus, delivered in the frame's
 * input stage, outside the scene walks; a custom event is emitted by a
 * script and reaches its listeners at once, inside the emitting call. The
 * transitions an animator's graph takes reach the scripts on its node as
 * their @c on_animation_state hook, and the clip events its clips cross as
 * their @c on_animation_event hook, after the fixed step's animators have
 * advanced. A smart object's claims, uses and releases reach the scripts on
 * its node as their @c on_smart_object_use hook, as they happen.
 */

#define LOG_CATEGORY "script"

#include <runtime/scripting/lua_state.hpp>

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

#include <alpha/config.hpp>
#include <core/event.hpp>
#include <core/event_engine.hpp>
#include <core/input.hpp>
#include <core/log.hpp>
#include <core/os/os.hpp>
#include <platform/window.hpp>
#include <runtime/ai/smart_objects.hpp>
#include <runtime/animation/animation_graph.hpp>
#include <runtime/components/animator_component.hpp>
#include <runtime/components/sequence_player_component.hpp>
#include <runtime/content_chunks.hpp>
#include <runtime/localization.hpp>
#if ALPHA_WITH_AUDIO
#include <runtime/dialogue.hpp>
#include <runtime/music_player.hpp>
#endif
#include <runtime/node.hpp>
#include <runtime/world_streaming.hpp>

namespace
{
    using runtime::scripting::raise;

    // The events the engine emits; a script listens to them but cannot emit them.
    constexpr std::array<std::string_view, 21> k_engine_events = {
        "quit",
        "app_suspended",
        "app_resumed",
        "audio_unlocked",
        "fullscreen_changed",
        "pointer_lock_lost",
        "key_down",
        "key_up",
        "mouse_down",
        "mouse_up",
        "scene_loaded",
        "save_written",
        "save_loaded",
        "locale_changed",
        "chunk_mounted",
        "data_layer_streamed",
        "music_beat",
        "music_bar",
        "dialogue_line_started",
        "dialogue_line_finished",
        "dialogue_line_interrupted",
    };

    bool is_engine_event(std::string_view name)
    {
        for (const std::string_view engine_event : k_engine_events)
        {
            if (engine_event == name)
            {
                return true;
            }
        }
        return false;
    }

    std::string name_or_unknown(const std::optional<std::string>& name)
    {
        return name.value_or("unknown");
    }

    // Subscribes @p host to the bus's @c E events, handing each to the scripts listening to @p name as the payload
    // @p describe builds.
    template<typename E, typename Describe>
    void forward(runtime::script_host::state& host, const char* name, Describe describe)
    {
        runtime::script_host::state* owner = &host;
        host.bus_subscriptions.push_back(host.events->subscribe<E>(
            [owner, name, describe](const E& event)
            {
                const auto found = owner->listeners.find(std::string_view{name});
                if (found == owner->listeners.end() || found->second.empty())
                {
                    return;
                }
                sol::state_view lua{owner->lua};
                owner->emit(name, describe(lua, event));
            }));
    }
} // namespace

void runtime::scripting::bind_events(script_host::state& host)
{
    sol::state& lua = host.lua;
    script_host::state* owner = &host;
    sol::table events = lua.create_named_table("events");
    events["on"] = [owner](const std::string& name, sol::function listener)
    {
        if (owner->running == nullptr)
        {
            raise("events.on subscribes from a hook (on_start, say), so the subscription has a behaviour to "
                  "belong to");
        }
        if (name.empty())
        {
            raise("an event is named by a non-empty string");
        }
        return owner->subscribe(name, *owner->running, std::move(listener));
    };
    events["off"] = [owner](std::uint64_t id) { return owner->unsubscribe(id); };
    events["emit"] = [owner](const std::string& name, sol::optional<sol::object> payload, sol::this_state state)
    {
        if (name.empty())
        {
            raise("an event is named by a non-empty string");
        }
        if (is_engine_event(name))
        {
            raise("'" + name + "' is an engine event, which only the engine emits");
        }
        owner->emit(name, payload ? *payload : sol::make_object(state, sol::lua_nil));
    };

    // engine.quit(): asks the engine to quit, as closing the window does; the frame loop ends once the frame is done.
    sol::table engine = lua.create_named_table("engine");
    // engine.environment(name): an environment variable of the engine's own, named ALPHAENGINE_..., or nil; a
    // script reaches nothing else of the process.
    engine["environment"] = [](const std::string& name) -> sol::optional<std::string>
    {
        if (!name.starts_with("ALPHAENGINE_"))
        {
            raise("engine.environment reads only the engine's own variables, whose names start with ALPHAENGINE_");
        }
        std::optional<std::string> value = core::os::environment_variable(name.c_str());
        if (!value.has_value() || value->empty())
        {
            return sol::nullopt;
        }
        return *value;
    };
    engine["quit"] = [owner]
    {
        if (owner->events != nullptr)
        {
            owner->events->emit<core::quit_requested>();
        }
    };

    // window: fullscreen and relative mouse mode (the pointer lock, in a browser). Without a window (a headless
    // engine, a unit test's) each reads off and asks for nothing.
    sol::table window = lua.create_named_table("window");
    window["fullscreen"] = [owner] { return owner->window != nullptr && owner->window->is_fullscreen(); };
    window["set_fullscreen"] = [owner](bool fullscreen)
    {
        if (owner->window != nullptr)
        {
            owner->window->set_fullscreen(fullscreen);
        }
    };
    window["relative_mouse"] = [owner] { return owner->window != nullptr && owner->window->relative_mouse_mode(); };
    window["set_relative_mouse"] = [owner](bool relative)
    {
        if (owner->window != nullptr)
        {
            owner->window->set_relative_mouse_mode(relative);
        }
    };

    if (host.events == nullptr)
    {
        return;
    }
    // on_animation_state(layer, state, previous) on the scripts of the animator's node, by name.
    host.bus_subscriptions.push_back(host.events->subscribe<runtime::animation_transition_event>(
        [owner](const runtime::animation_transition_event& event)
        {
            if (event.owner == nullptr || event.graph == nullptr ||
                event.transition.layer >= event.graph->layers.size())
            {
                return;
            }
            const runtime::animation::graph_layer& layer = event.graph->layers[event.transition.layer];
            const auto state_name = [&layer](std::size_t state)
            { return state < layer.states.size() ? layer.states[state].name : std::string{}; };
            sol::state_view lua_view{owner->lua};
            const sol::object args[] = {sol::make_object(lua_view, layer.name),
                                        sol::make_object(lua_view, state_name(event.transition.to_state)),
                                        sol::make_object(lua_view, state_name(event.transition.from_state))};
            owner->dispatch(*event.owner, "on_animation_state", args);
        }));
    // A sequence's event key, as the event it names, unless that is an engine event.
    host.bus_subscriptions.push_back(host.events->subscribe<runtime::sequence_event>(
        [owner](const runtime::sequence_event& event)
        {
            const auto found = owner->listeners.find(event.name);
            if (found == owner->listeners.end() || found->second.empty() || event.player == nullptr)
            {
                return;
            }
            if (is_engine_event(event.name))
            {
                LOG_WRN("a sequence on '%s' emits '%.*s', an engine event, which only the engine emits",
                        event.player->name().c_str(),
                        static_cast<int>(event.name.size()),
                        event.name.data());
                return;
            }
            sol::state_view lua_view{owner->lua};
            sol::table payload = lua_view.create_table(0, 2);
            payload["sequence"] = runtime::scripting::make_node_ref(*event.player);
            payload["time"] = event.time;
            owner->emit(event.name, payload);
        }));
    // on_animation_event(name, data, weight, clip) on the scripts of the animator's node; data is nil when empty.
    host.bus_subscriptions.push_back(host.events->subscribe<runtime::animation_clip_event>(
        [owner](const runtime::animation_clip_event& event)
        {
            if (event.owner == nullptr || event.fired.event == nullptr)
            {
                return;
            }
            const runtime::animation::clip_event& fired = *event.fired.event;
            sol::state_view lua_view{owner->lua};
            const sol::object args[] = {
                sol::make_object(lua_view, fired.name),
                fired.data.empty() ? sol::make_object(lua_view, sol::lua_nil) : sol::make_object(lua_view, fired.data),
                sol::make_object(lua_view, event.fired.weight),
                event.fired.clip != nullptr ? sol::make_object(lua_view, event.fired.clip->name())
                                            : sol::make_object(lua_view, sol::lua_nil)};
            owner->dispatch(*event.owner, "on_animation_event", args);
        }));
    // on_smart_object_use(kind, user, slot, action) on the scripts of the smart object's node.
    host.bus_subscriptions.push_back(host.events->subscribe<runtime::ai::smart_object_event>(
        [owner](const runtime::ai::smart_object_event& event)
        {
            if (event.object == nullptr)
            {
                return;
            }
            sol::state_view lua_view{owner->lua};
            const sol::object args[] = {
                sol::make_object(lua_view, std::string{runtime::ai::smart_object_event_name(event.kind)}),
                event.user != nullptr ? sol::make_object(lua_view, runtime::scripting::make_node_ref(*event.user))
                                      : sol::make_object(lua_view, sol::lua_nil),
                event.slot != nullptr ? sol::make_object(lua_view, runtime::scripting::make_node_ref(*event.slot))
                                      : sol::make_object(lua_view, sol::lua_nil),
                event.action.empty() ? sol::make_object(lua_view, sol::lua_nil)
                                     : sol::make_object(lua_view, std::string{event.action})};
            owner->dispatch(*event.object, "on_smart_object_use", args);
        }));
#if ALPHA_WITH_AUDIO
    forward<runtime::music_beat>(host,
                                 "music_beat",
                                 [](sol::state_view& view, const runtime::music_beat& event)
                                 {
                                     sol::table payload = view.create_table(0, 4);
                                     payload["state"] = event.state;
                                     payload["bar"] = event.bar;
                                     payload["beat"] = event.beat;
                                     payload["frame"] = event.frame;
                                     return sol::object{payload};
                                 });
    forward<runtime::music_bar>(host,
                                "music_bar",
                                [](sol::state_view& view, const runtime::music_bar& event)
                                {
                                    sol::table payload = view.create_table(0, 3);
                                    payload["state"] = event.state;
                                    payload["bar"] = event.bar;
                                    payload["frame"] = event.frame;
                                    return sol::object{payload};
                                });
    forward<runtime::dialogue_line_started>(host,
                                            "dialogue_line_started",
                                            [](sol::state_view& view, const runtime::dialogue_line_started& event)
                                            {
                                                sol::table payload = view.create_table(0, 8);
                                                payload["id"] = event.id;
                                                payload["line"] = event.line;
                                                payload["channel"] = event.channel;
                                                payload["speaker"] = event.speaker;
                                                payload["text"] = event.text;
                                                payload["duration"] = event.duration;
                                                payload["elapsed"] = event.elapsed;
                                                payload["relocalized"] = event.relocalized;
                                                return sol::object{payload};
                                            });
    forward<runtime::dialogue_line_finished>(host,
                                             "dialogue_line_finished",
                                             [](sol::state_view& view, const runtime::dialogue_line_finished& event)
                                             {
                                                 sol::table payload = view.create_table(0, 3);
                                                 payload["id"] = event.id;
                                                 payload["line"] = event.line;
                                                 payload["channel"] = event.channel;
                                                 return sol::object{payload};
                                             });
    forward<runtime::dialogue_line_interrupted>(
        host,
        "dialogue_line_interrupted",
        [](sol::state_view& view, const runtime::dialogue_line_interrupted& event)
        {
            sol::table payload = view.create_table(0, 4);
            payload["id"] = event.id;
            payload["line"] = event.line;
            payload["channel"] = event.channel;
            payload["by"] = event.by;
            return sol::object{payload};
        });
#endif
    forward<core::quit_requested>(host,
                                  "quit",
                                  [](sol::state_view& view, const core::quit_requested&)
                                  { return sol::make_object(view, sol::lua_nil); });
    forward<core::app_suspended>(host,
                                 "app_suspended",
                                 [](sol::state_view& view, const core::app_suspended&)
                                 { return sol::make_object(view, sol::lua_nil); });
    forward<core::app_resumed>(host,
                               "app_resumed",
                               [](sol::state_view& view, const core::app_resumed&)
                               { return sol::make_object(view, sol::lua_nil); });
    forward<core::window_fullscreen>(host,
                                     "fullscreen_changed",
                                     [](sol::state_view& view, const core::window_fullscreen& event)
                                     {
                                         sol::table payload = view.create_table(0, 1);
                                         payload["fullscreen"] = event.m_fullscreen;
                                         return sol::object{payload};
                                     });
    forward<core::pointer_lock_lost>(host,
                                     "pointer_lock_lost",
                                     [](sol::state_view& view, const core::pointer_lock_lost&)
                                     { return sol::make_object(view, sol::lua_nil); });
    forward<core::audio_unlocked>(host,
                                  "audio_unlocked",
                                  [](sol::state_view& view, const core::audio_unlocked&)
                                  { return sol::make_object(view, sol::lua_nil); });
    forward<runtime::locale_changed>(host,
                                     "locale_changed",
                                     [](sol::state_view& view, const runtime::locale_changed& event)
                                     {
                                         sol::table payload = view.create_table(0, 2);
                                         payload["locale"] = event.locale;
                                         payload["previous"] = event.previous;
                                         return sol::object{payload};
                                     });
    forward<runtime::chunk_mounted>(host,
                                    "chunk_mounted",
                                    [](sol::state_view& view, const runtime::chunk_mounted& event)
                                    {
                                        sol::table payload = view.create_table(0, 1);
                                        payload["name"] = event.name;
                                        return sol::object{payload};
                                    });
    forward<runtime::data_layer_streamed>(host,
                                          "data_layer_streamed",
                                          [](sol::state_view& view, const runtime::data_layer_streamed& event)
                                          {
                                              sol::table payload = view.create_table(0, 2);
                                              payload["name"] = event.name;
                                              payload["state"] = std::string{assets::to_string(event.state)};
                                              return sol::object{payload};
                                          });
    forward<core::key_down>(host,
                            "key_down",
                            [](sol::state_view& view, const core::key_down& event)
                            {
                                sol::table payload = view.create_table(0, 3);
                                payload["key"] = name_or_unknown(core::key_name(event.m_key_code));
                                payload["layout_key"] = name_or_unknown(core::key_name(event.m_layout_key_code));
                                payload["repeat"] = event.m_repeat;
                                return sol::object{payload};
                            });
    forward<core::key_up>(host,
                          "key_up",
                          [](sol::state_view& view, const core::key_up& event)
                          {
                              sol::table payload = view.create_table(0, 2);
                              payload["key"] = name_or_unknown(core::key_name(event.m_key_code));
                              payload["layout_key"] = name_or_unknown(core::key_name(event.m_layout_key_code));
                              return sol::object{payload};
                          });
    forward<core::mouse_key_down>(host,
                                  "mouse_down",
                                  [](sol::state_view& view, const core::mouse_key_down& event)
                                  {
                                      sol::table payload = view.create_table(0, 3);
                                      payload["button"] = name_or_unknown(core::mouse_button_name(event.m_key_code));
                                      payload["x"] = event.m_x;
                                      payload["y"] = event.m_y;
                                      return sol::object{payload};
                                  });
    forward<core::mouse_key_up>(host,
                                "mouse_up",
                                [](sol::state_view& view, const core::mouse_key_up& event)
                                {
                                    sol::table payload = view.create_table(0, 3);
                                    payload["button"] = name_or_unknown(core::mouse_button_name(event.m_key_code));
                                    payload["x"] = event.m_x;
                                    payload["y"] = event.m_y;
                                    return sol::object{payload};
                                });
}
