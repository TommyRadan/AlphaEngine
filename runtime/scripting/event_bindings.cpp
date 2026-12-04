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
 * script and reaches its listeners at once, inside the emitting call.
 */

#define LOG_CATEGORY "script"

#include <runtime/scripting/lua_state.hpp>

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

#include <core/event.hpp>
#include <core/event_engine.hpp>
#include <core/input.hpp>
#include <core/os/os.hpp>
#include <runtime/localization.hpp>

namespace
{
    using runtime::scripting::raise;

    // The events the engine emits; a script listens to them but cannot emit them.
    constexpr std::array<std::string_view, 9> k_engine_events = {
        "quit",
        "key_down",
        "key_up",
        "mouse_down",
        "mouse_up",
        "scene_loaded",
        "save_written",
        "save_loaded",
        "locale_changed",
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

    if (host.events == nullptr)
    {
        return;
    }
    forward<core::quit_requested>(host,
                                  "quit",
                                  [](sol::state_view& view, const core::quit_requested&)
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
