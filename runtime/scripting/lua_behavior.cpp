// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#define LOG_CATEGORY "script"

#include <runtime/scripting/lua_behavior.hpp>

#include <algorithm>
#include <exception>
#include <filesystem>
#include <utility>

#include <assets/visual_script.hpp>
#include <core/log.hpp>
#include <core/os/os.hpp>
#include <runtime/components/behavior_component.hpp>
#include <runtime/engine_services.hpp>
#include <runtime/node.hpp>
#include <runtime/scene.hpp>
#include <runtime/scripting/lua_state.hpp>

namespace
{
    // The Lua side of @p host, or null when there is none or it is not up.
    runtime::script_host::state* host_state(runtime::script_host* host)
    {
        return host != nullptr ? host->get_state() : nullptr;
    }

    // One spelling per script: lexically normal, forward slashes.
    std::string normalise(const std::string& path)
    {
        if (path.empty())
        {
            return path;
        }
        const std::u8string text = core::os::utf8_path(path).lexically_normal().generic_u8string();
        return std::string(text.begin(), text.end());
    }
} // namespace

runtime::lua_behavior::lua_behavior(script_host* host) : m_host{host}, m_instance{std::make_unique<instance>()} {}

runtime::lua_behavior::lua_behavior(script_host& host, std::string script) : lua_behavior(&host)
{
    set_script(std::move(script));
}

runtime::lua_behavior::~lua_behavior()
{
    release_script(false);
}

const std::string& runtime::lua_behavior::script() const noexcept
{
    return m_script;
}

bool runtime::lua_behavior::is_loaded() const noexcept
{
    const instance& state = *m_instance;
    return state.script != nullptr && state.script->loaded && state.self.valid();
}

bool runtime::lua_behavior::has_failed() const noexcept
{
    return m_instance->failed;
}

bool runtime::lua_behavior::set_script(std::string script)
{
    script = normalise(script);
    if (script == m_script && (script.empty() || is_loaded()))
    {
        return true;
    }

    release_script(true);
    m_script = std::move(script);
    if (m_script.empty())
    {
        return true;
    }

    script_host::state* host = host_state(m_host);
    if (host == nullptr)
    {
        LOG_ERR("lua_behavior: the script host is not running; '%s' is not loaded", m_script.c_str());
        return false;
    }
    instance& state = *m_instance;
    scripting::script_class& loaded = host->acquire(m_script);
    loaded.behaviors.push_back(this);
    state.host = host;
    state.script = &loaded;
    if (!loaded.loaded)
    {
        // The error is logged; a hot reload binds the behaviour once the
        // script loads.
        return false;
    }
    state.self = host->make_self(loaded);
    // Swapping the script of an enabled behaviour starts the new one as a
    // fresh behaviour would start.
    if (is_enabled())
    {
        on_enable();
    }
    return true;
}

void runtime::lua_behavior::release_script(bool end_hooks)
{
    instance& state = *m_instance;
    if (end_hooks && is_loaded() && !state.failed)
    {
        on_disable();
        if (state.node_bound)
        {
            call("on_destroy");
        }
    }
    if (state.script != nullptr)
    {
        std::erase(state.script->behaviors, this);
    }
    if (state.host != nullptr)
    {
        state.host->drop_listeners(*this);
    }
    state.script = nullptr;
    state.host = nullptr;
    state.self = sol::table{};
    state.node_bound = false;
    state.started = false;
    state.enabled = false;
    state.failed = false;
}

void runtime::lua_behavior::call(const char* hook, const double* delta_time)
{
    script_host::state::invoke(*this, hook, delta_time, {});
}

void runtime::script_host::state::invoke(lua_behavior& behavior,
                                         const char* hook,
                                         const double* delta_time,
                                         std::span<const sol::object> args)
{
    lua_behavior::instance& state = *behavior.m_instance;
    if (state.host == nullptr || !behavior.is_loaded() || state.failed)
    {
        return;
    }
    // self.node, once the behaviour runs on its node, even when the class defines no hook to call yet.
    if (!state.node_bound)
    {
        state.self.raw_set("node", scripting::make_node_ref(behavior.owner()));
        state.node_bound = true;
    }
    if (!state.script->defines(hook))
    {
        return;
    }
    script_host::state& host = *state.host;
    std::string error;
    bool succeeded = false;
    lua_behavior* previous = host.running;
    host.running = &behavior;
    try
    {
        succeeded = host.call(state.self, hook, delta_time, args, error);
    }
    catch (const std::exception& exception)
    {
        error = exception.what();
    }
    host.running = previous;
    if (!succeeded)
    {
        fail(behavior, hook, error);
    }
}

void runtime::script_host::state::fail(lua_behavior& behavior, const char* what, const std::string& error)
{
    behavior.m_instance->failed = true;
    // A stopped behaviour lets go of what it pressed through input.simulate: nothing of it runs to let go later.
    if (script_host::state* host = behavior.m_instance->host; host != nullptr && host->input_simulator != nullptr)
    {
        host->input_simulator->release(reinterpret_cast<core::input_simulator::owner_id>(&behavior));
    }
    const core::string_id& name = behavior.owner().name();
    LOG_ERR("lua_behavior on node '%s': %s of script '%s' failed; the behaviour is stopped: %s",
            name.empty() ? "<unnamed>" : name.c_str(),
            what,
            behavior.m_script.c_str(),
            error.c_str());
}

void runtime::script_host::state::dispatch(node& target, const char* hook, std::span<const sol::object> args)
{
    auto* holder = target.get_component<behavior_component>();
    if (holder == nullptr)
    {
        return;
    }
    // Marked as a walk, so the structural changes a hook asks for wait for the scene's next drain, as they do
    // from an update: the contacts are reported while the physics world is still handing them out.
    const scene::traversal_scope walking{target.scene()};
    // By index: a hook may add behaviours to the node, which grows the list.
    for (std::size_t index = 0; index < holder->size(); ++index)
    {
        auto* logic = dynamic_cast<lua_behavior*>(holder->at(index));
        if (logic == nullptr || logic->m_instance->host != this || !logic->is_enabled() || !logic->ensure_started())
        {
            continue;
        }
        invoke(*logic, hook, nullptr, args);
    }
}

bool runtime::lua_behavior::ensure_started()
{
    instance& state = *m_instance;
    if (!is_loaded() || state.failed)
    {
        return false;
    }
    if (!state.started)
    {
        // Marked only once it has succeeded: an on_start that failed runs
        // again after a hot reload brings the behaviour back.
        call("on_start");
        state.started = !state.failed;
        // What a save game restores, once the start cannot reset it.
        if (state.started && !state.after_start.empty())
        {
            std::vector<std::function<void()>> waiting = std::move(state.after_start);
            state.after_start.clear();
            for (const std::function<void()>& action : waiting)
            {
                action();
            }
        }
    }
    return !state.failed;
}

void runtime::lua_behavior::on_enable()
{
    instance& state = *m_instance;
    if (is_loaded() && !state.failed && !state.enabled)
    {
        state.enabled = true;
        call("on_enable");
    }
}

void runtime::lua_behavior::on_start()
{
    ensure_started();
}

void runtime::lua_behavior::on_fixed_update(double delta_time)
{
    if (ensure_started())
    {
        call("on_fixed_update", &delta_time);
    }
}

void runtime::lua_behavior::on_update(double delta_time)
{
    if (ensure_started())
    {
        call("on_update", &delta_time);
    }
}

void runtime::lua_behavior::on_disable()
{
    instance& state = *m_instance;
    if (is_loaded() && !state.failed && state.enabled)
    {
        state.enabled = false;
        call("on_disable");
    }
}

void runtime::lua_behavior::on_destroy()
{
    call("on_destroy");
}

std::vector<runtime::field_info> runtime::lua_behavior::property_fields() const
{
    std::vector<field_info> fields;
    if (!is_loaded())
    {
        return fields;
    }
    for (const scripting::script_property& property : m_instance->script->properties)
    {
        field_info field;
        field.name = property.name;
        field.kind = property.kind;
        field.get = [name = property.name](const void* object)
        { return static_cast<const lua_behavior*>(object)->property(name).value_or(field_value{}); };
        field.set = [name = property.name](void* object, const field_value& value, const engine_services*)
        { return static_cast<lua_behavior*>(object)->set_property(name, value); };
        fields.push_back(std::move(field));
    }
    return fields;
}

std::optional<runtime::field_value> runtime::lua_behavior::property(std::string_view name) const
{
    if (!is_loaded())
    {
        return std::nullopt;
    }
    const instance& state = *m_instance;
    const scripting::script_property* property = state.script->find_property(name);
    if (property == nullptr)
    {
        return std::nullopt;
    }
    if (std::optional<field_value> current =
            scripting::to_field_value(state.self.raw_get<sol::object>(property->name), *property))
    {
        return current;
    }
    // The script put something of another kind there; the default stands in.
    return scripting::to_field_value(property->initial, *property);
}

std::optional<runtime::visual_script_trace> runtime::lua_behavior::read_visual_script_trace() const
{
    if (!is_loaded() || !assets::is_visual_script_path(m_script))
    {
        return std::nullopt;
    }
    // The generated script keeps its record in self under names a script's
    // own fields cannot take (assets/visual_script.cpp).
    const sol::table& self = m_instance->self;
    visual_script_trace trace;
    if (const sol::optional<double> step = self.raw_get<sol::optional<double>>("__vs_step"); step.has_value())
    {
        trace.step = static_cast<std::uint64_t>(*step);
    }
    if (const sol::optional<sol::table> nodes = self.raw_get<sol::optional<sol::table>>("__vs_trace");
        nodes.has_value())
    {
        for (const auto& [key, value] : *nodes)
        {
            if (key.get_type() == sol::type::string && value.get_type() == sol::type::number)
            {
                trace.nodes.emplace_back(key.as<std::string>(), static_cast<std::uint64_t>(value.as<double>()));
            }
        }
        std::sort(trace.nodes.begin(), trace.nodes.end());
    }
    return trace;
}

bool runtime::lua_behavior::set_property(std::string_view name, const field_value& value)
{
    if (!is_loaded())
    {
        return false;
    }
    instance& state = *m_instance;
    const scripting::script_property* property = state.script->find_property(name);
    if (property == nullptr)
    {
        return false;
    }
    std::optional<sol::object> converted = scripting::to_lua_value(state.host->lua, value, *property);
    if (!converted.has_value())
    {
        return false;
    }
    state.self.raw_set(property->name, *converted);
    return true;
}

void runtime::script_host::state::rebind(lua_behavior& behavior,
                                         const std::vector<scripting::script_property>& previous)
{
    lua_behavior::instance& bound = *behavior.m_instance;
    const scripting::script_class& script = *bound.script;
    bound.failed = false;

    if (!bound.self.valid())
    {
        // The script had never loaded: the behaviour starts now, as a fresh
        // one would.
        bound.self = make_self(script);
        bound.node_bound = false;
        bound.started = false;
        bound.enabled = false;
        if (behavior.is_enabled())
        {
            behavior.on_enable();
        }
        return;
    }

    refresh_properties(bound.self, script, previous);
}

void runtime::script_host::state::refresh_properties(sol::table& self,
                                                     const scripting::script_class& script,
                                                     const std::vector<scripting::script_property>& previous)
{
    for (const scripting::script_property& property : script.properties)
    {
        const auto before = std::find_if(previous.begin(),
                                         previous.end(),
                                         [&](const scripting::script_property& old)
                                         { return old.name == property.name && old.kind == property.kind; });
        const bool kept =
            before != previous.end() && self.raw_get<sol::object>(property.name).get_type() != sol::type::lua_nil;
        if (!kept)
        {
            self.raw_set(property.name, scripting::copy_value(lua, property.initial));
        }
    }
    for (const scripting::script_property& old : previous)
    {
        if (script.find_property(old.name) == nullptr)
        {
            self.raw_set(old.name, sol::lua_nil);
        }
    }
}

void runtime::script_host::state::detach(lua_behavior& behavior)
{
    lua_behavior::instance& bound = *behavior.m_instance;
    if (bound.host != nullptr)
    {
        bound.host->drop_listeners(behavior);
    }
    bound.self = sol::table{};
    bound.script = nullptr;
    bound.host = nullptr;
    bound.node_bound = false;
}

sol::object runtime::script_host::state::self_of(const lua_behavior& behavior)
{
    if (!behavior.is_loaded())
    {
        return sol::object{};
    }
    return behavior.m_instance->self;
}

const runtime::scripting::script_class* runtime::script_host::state::script_of(const lua_behavior& behavior)
{
    return behavior.m_instance->script;
}

void runtime::register_lua_behavior(type_registry& registry)
{
    registry
        .register_behavior<runtime::lua_behavior>(
            "lua_behavior",
            [](const engine_services* services)
            { return std::make_unique<runtime::lua_behavior>(services != nullptr ? services->scripts : nullptr); })
        .field("script", &runtime::lua_behavior::script, &runtime::lua_behavior::set_script)
        .asset("script")
        .construct_only()
        .instance_fields([](const runtime::lua_behavior& behavior) { return behavior.property_fields(); })
        .lossy_reason(
            [](const runtime::lua_behavior& behavior) -> std::string
            {
                if (behavior.script().empty() || behavior.is_loaded())
                {
                    return {};
                }
                return "script '" + behavior.script() + "' did not load, so its properties are not saved";
            })
        .saved();
}
