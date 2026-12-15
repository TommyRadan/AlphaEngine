// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file ui_bindings.cpp
 * @brief UI widgets for scripts: panels and labels on nodes, with click and
 *        hover callbacks (runtime/scripting/lua_behavior.hpp lists the API).
 *
 * A widget is the UI element a node's @ref runtime::ui_element_component
 * draws; a script holds it as a handle over the node, which finds the
 * element again on every use. The click and hover callbacks belong to the
 * behaviour whose hook set them, as event subscriptions do, and are called
 * from the mouse events the engine's event bus delivers in the input stage,
 * so they keep working while the game is paused.
 */

#define LOG_CATEGORY "script"

#include <runtime/scripting/lua_state.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <exception>
#include <memory>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

#include <assets/color.hpp>
#include <assets/engine_content.hpp>
#include <core/event.hpp>
#include <core/event_engine.hpp>
#include <core/input.hpp>
#include <core/log.hpp>
#include <core/math/math.hpp>
#include <platform/window.hpp>
#include <rendering_engine/render_world.hpp>
#include <rendering_engine/renderer.hpp>
#include <rendering_engine/resources/asset_cache.hpp>
#include <rendering_engine/ui/label.hpp>
#include <rendering_engine/ui/layout_rect.hpp>
#include <rendering_engine/ui/panel.hpp>
#include <rendering_engine/ui/widgets.hpp>
#include <runtime/accessibility_bridge.hpp>
#include <runtime/components/ui_anchor_component.hpp>
#include <runtime/components/ui_document_component.hpp>
#include <runtime/components/ui_element_component.hpp>
#include <runtime/components/ui_panel_component.hpp>
#include <runtime/localization.hpp>
#include <runtime/node.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_manager.hpp>
#include <runtime/ui_accessibility.hpp>
#include <runtime/ui_binding.hpp>
#include <runtime/ui_events.hpp>
#include <runtime/ui_instance.hpp>
#include <runtime/ui_pointer.hpp>
#include <runtime/ui_screens.hpp>

namespace
{
    namespace math = core::math;
    namespace ui = rendering_engine::ui;
    using runtime::scripting::node_ref;
    using runtime::scripting::raise;

    /**
     * @brief The value of @p key in @p table as a @p T, when it holds one.
     *
     * The key reaches sol2 as a pointer rather than as a string literal's
     * array: sol2 instantiates its field lookup once per literal length,
     * GCC's identical code folding merges those instantiations, and its -O3
     * array-bounds check then reports a read past the shorter literal.
     */
    template<typename T>
    sol::optional<T> optional_field(const sol::table& table, const char* key)
    {
        return table.get<sol::optional<T>>(key);
    }

    std::string label_of(const runtime::node& target)
    {
        return target.name().empty() ? std::string{"<unnamed>"} : std::string{target.name().view()};
    }

    /** @brief A widget as a script holds it: the node whose UI element it is. */
    struct widget_ref
    {
        node_ref owner;

        ui::element& resolve() const
        {
            runtime::node& target = owner.resolve();
            const auto* component = target.get_component<runtime::ui_element_component>();
            if (component == nullptr || component->get() == nullptr)
            {
                raise("node '" + label_of(target) + "' has no UI widget any more");
            }
            return *component->get();
        }

        ui::panel* panel() const
        {
            return dynamic_cast<ui::panel*>(&resolve());
        }

        ui::label* label() const
        {
            return dynamic_cast<ui::label*>(&resolve());
        }

        ui::panel& panel(const char* field) const
        {
            ui::panel* found = panel();
            if (found == nullptr)
            {
                raise(std::string{"only a panel has a "} + field);
            }
            return *found;
        }

        ui::label& label(const char* field) const
        {
            ui::label* found = label();
            if (found == nullptr)
            {
                raise(std::string{"only a label has a "} + field);
            }
            return *found;
        }

        // The element's layout, for reading back what was set.
        const ui::layout_rect& rect() const
        {
            if (const ui::panel* found = panel())
            {
                return found->get_rect();
            }
            if (const ui::label* found = label())
            {
                return found->get_rect();
            }
            raise("this widget has no layout to read");
        }
    };

    // The document @p self belongs to and its entry there; an error for a widget of no document.
    std::pair<runtime::ui_document_state*, runtime::ui_document_state::widget_entry*>
    document_of(const widget_ref& self)
    {
        runtime::node& target = self.owner.resolve();
        runtime::ui_document_state* document = runtime::find_ui_document(target);
        if (document == nullptr)
        {
            raise("node '" + label_of(target) + "' is no widget of a UI document, so it has no classes or states");
        }
        return {document, document->find(target)};
    }

    // The document and entry of @p self when it is a text field; nothing for another widget.
    std::optional<std::pair<runtime::ui_document_state*, runtime::ui_document_state::widget_entry*>>
    text_field_of(const widget_ref& self)
    {
        runtime::node* target = self.owner.get();
        runtime::ui_document_state* document = target != nullptr ? runtime::find_ui_document(*target) : nullptr;
        runtime::ui_document_state::widget_entry* entry = document != nullptr ? document->find(*target) : nullptr;
        if (entry == nullptr || entry->edit == nullptr)
        {
            return std::nullopt;
        }
        return std::pair{document, entry};
    }

    ui::state_flags state_of(const std::string& name)
    {
        const std::optional<ui::state_flags> state = ui::state_from_name(name);
        if (!state)
        {
            raise("'" + name + "' is not a widget state (hover, pressed, focus, disabled, selected)");
        }
        return *state;
    }

    /** @brief The widgets of a UI document a script instantiated, by name. */
    struct ui_ref
    {
        std::shared_ptr<runtime::ui_instance> instance;
    };

    // An anchored document as a script holds it: its node, the component found again on every use.
    struct ui_anchor_ref
    {
        node_ref owner;

        runtime::ui_anchor_component& resolve() const
        {
            runtime::node& target = owner.resolve();
            auto* anchor = target.get_component<runtime::ui_anchor_component>();
            if (anchor == nullptr)
            {
                raise("the node has no ui_anchor");
            }
            return *anchor;
        }
    };

    // A world panel as a script holds it: its node, the component found again on every use.
    struct ui_panel_ref
    {
        node_ref owner;

        runtime::ui_panel_component& resolve() const
        {
            runtime::node& target = owner.resolve();
            auto* panel = target.get_component<runtime::ui_panel_component>();
            if (panel == nullptr)
            {
                raise("the node has no ui_panel");
            }
            return *panel;
        }
    };

    /**
     * @brief A view model over a Lua table (Lua's @c ui.view_model): its
     *        fields by name, nested tables' by dotted paths. The table is
     *        held in the Lua state while it is open, and let go of without
     *        touching it once it has closed.
     */
    class lua_view_model final : public runtime::ui_view_model
    {
    public:
        lua_view_model(sol::table data, std::weak_ptr<int> alive) : m_data{std::move(data)}, m_alive{std::move(alive)}
        {
        }

        ~lua_view_model() override
        {
            if (m_alive.expired())
            {
                m_data.abandon();
            }
        }

        lua_view_model(const lua_view_model&) = delete;
        lua_view_model& operator=(const lua_view_model&) = delete;
        lua_view_model(lua_view_model&&) = delete;
        lua_view_model& operator=(lua_view_model&&) = delete;

        std::optional<runtime::ui_value> get(std::string_view path) const override
        {
            std::optional<sol::table> parent;
            std::string_view last;
            if (!walk(path, parent, last))
            {
                return std::nullopt;
            }
            const sol::object value = field(*parent, last);
            switch (value.get_type())
            {
            case sol::type::boolean:
                return runtime::ui_value{value.as<bool>()};
            case sol::type::number:
                return runtime::ui_value{value.as<double>()};
            case sol::type::string:
                return runtime::ui_value{value.as<std::string>()};
            default:
                return std::nullopt;
            }
        }

        bool set(std::string_view path, const runtime::ui_value& value) override
        {
            std::optional<sol::table> parent;
            std::string_view last;
            if (!walk(path, parent, last))
            {
                return false;
            }
            if (field(*parent, last).get_type() == sol::type::lua_nil)
            {
                return false;
            }
            const auto write = [&](const auto& key)
            {
                std::visit(
                    [&](const auto& held)
                    {
                        using held_type = std::decay_t<decltype(held)>;
                        if constexpr (std::is_same_v<held_type, std::monostate>)
                        {
                            parent->raw_set(key, sol::lua_nil);
                        }
                        else
                        {
                            parent->raw_set(key, held);
                        }
                    },
                    value);
            };
            if (const std::optional<std::int64_t> index = index_of(last))
            {
                write(*index);
            }
            else
            {
                write(std::string{last});
            }
            notify(path);
            return true;
        }

        std::optional<std::size_t> count(std::string_view path) const override
        {
            std::optional<sol::table> parent;
            std::string_view last;
            if (!walk(path, parent, last))
            {
                return std::nullopt;
            }
            const sol::object value = field(*parent, last);
            if (value.get_type() != sol::type::table)
            {
                return std::nullopt;
            }
            return value.as<sol::table>().size();
        }

        std::vector<std::string> fields(std::string_view path) const override
        {
            std::vector<std::string> out;
            if (m_alive.expired())
            {
                return out;
            }
            sol::table at = m_data;
            if (!path.empty())
            {
                std::optional<sol::table> parent;
                std::string_view last;
                if (!walk(path, parent, last))
                {
                    return out;
                }
                const sol::object value = field(*parent, last);
                if (value.get_type() != sol::type::table)
                {
                    return out;
                }
                at = value.as<sol::table>();
            }
            // The named fields a binding reads or walks into, sorted, then the elements of the array part by number. A
            // name a path cannot reach is left out: digits alone, which a path reads as an element's number, or one
            // with a dot, which a path splits.
            for (const auto& [key, value] : at)
            {
                const sol::type type = value.get_type();
                const bool listed = type == sol::type::boolean || type == sol::type::number ||
                                    type == sol::type::string || type == sol::type::table;
                if (key.get_type() != sol::type::string || !listed)
                {
                    continue;
                }
                std::string name = key.as<std::string>();
                if (!name.empty() && name.find('.') == std::string::npos && !index_of(name).has_value())
                {
                    out.push_back(std::move(name));
                }
            }
            std::sort(out.begin(), out.end());
            const std::size_t elements = at.size();
            for (std::size_t index = 1; index <= elements; ++index)
            {
                out.push_back(std::to_string(index));
            }
            return out;
        }

    private:
        /** @brief @p part as an array index: digits alone, the way a path names a collection's element. */
        static std::optional<std::int64_t> index_of(std::string_view part)
        {
            if (part.empty() || part.size() > 18 ||
                !std::all_of(part.begin(), part.end(), [](char digit) { return digit >= '0' && digit <= '9'; }))
            {
                return std::nullopt;
            }
            std::int64_t index = 0;
            for (const char digit : part)
            {
                index = index * 10 + (digit - '0');
            }
            return index;
        }

        /** @brief @p table's field @p part, an array element where the part is a number. */
        static sol::object field(const sol::table& table, std::string_view part)
        {
            if (const std::optional<std::int64_t> index = index_of(part))
            {
                return table.raw_get<sol::object>(*index);
            }
            return table.raw_get<sol::object>(std::string{part});
        }

        /** @brief The table holding @p path's last part, which goes in @p last; false for a path that leaves the
         * tables. */
        bool walk(std::string_view path, std::optional<sol::table>& parent, std::string_view& last) const
        {
            if (m_alive.expired() || path.empty())
            {
                return false;
            }
            sol::table at = m_data;
            std::size_t start = 0;
            for (;;)
            {
                const std::size_t dot = path.find('.', start);
                if (dot == std::string_view::npos)
                {
                    last = path.substr(start);
                    parent = at;
                    return true;
                }
                const sol::object next = field(at, path.substr(start, dot - start));
                if (next.get_type() != sol::type::table)
                {
                    return false;
                }
                at = next.as<sol::table>();
                start = dot + 1;
            }
        }

        sol::table m_data;
        std::weak_ptr<int> m_alive;
    };

    /**
     * @brief A Lua function a document calls back (an animation's event or
     *        end), held while the Lua state is open and let go of without
     *        touching it once it has closed; called under the host's budget,
     *        an error logged, as the behaviour that set it, so what it presses
     *        through @c input.simulate goes with that behaviour. Once that
     *        behaviour has gone or an error has stopped it, the handler runs
     *        no more, as its listeners and widget callbacks do not.
     */
    class lua_handler
    {
    public:
        lua_handler(runtime::script_host::state& host, sol::protected_function function)
            : m_host{&host}, m_function{std::move(function)}, m_alive{host.alive}
        {
            if (host.running != nullptr)
            {
                m_owner = std::make_shared<runtime::lua_behavior*>(host.running);
                // The slots of the handlers gone go first, so a document played every frame keeps none of them.
                std::erase_if(host.handler_owners,
                              [](const std::weak_ptr<runtime::lua_behavior*>& slot) { return slot.expired(); });
                host.handler_owners.push_back(m_owner);
            }
        }

        ~lua_handler()
        {
            if (m_alive.expired())
            {
                m_function.abandon();
            }
        }

        lua_handler(const lua_handler&) = delete;
        lua_handler& operator=(const lua_handler&) = delete;
        lua_handler(lua_handler&&) = delete;
        lua_handler& operator=(lua_handler&&) = delete;

        void call(const char* what, const std::string* argument) const
        {
            if (m_alive.expired() || (m_owner != nullptr && (*m_owner == nullptr || (*m_owner)->has_failed())))
            {
                return;
            }
            std::vector<sol::object> args;
            if (argument != nullptr)
            {
                args.push_back(sol::make_object(m_host->lua, *argument));
            }
            std::string error;
            runtime::lua_behavior* previous = m_host->running;
            if (m_owner != nullptr)
            {
                m_host->running = *m_owner;
            }
            const bool called = m_host->call_function(m_function, args, error);
            m_host->running = previous;
            if (!called)
            {
                LOG_ERR("%s failed: %s", what, error.c_str());
            }
        }

    private:
        runtime::script_host::state* m_host;
        sol::protected_function m_function;
        std::weak_ptr<int> m_alive;
        // The behaviour that set the handler, emptied as it goes; none for a handler set outside a behaviour.
        std::shared_ptr<runtime::lua_behavior*> m_owner;
    };

    /** @brief What a Lua view model's proxy keeps of it: the model the documents share. */
    struct view_model_ref
    {
        std::shared_ptr<lua_view_model> model;
    };

    /**
     * @brief Lua's @c ui.view_model: a proxy over a table of its own, made
     *        from the fields given, whose writes (and its nested tables'
     *        writes, through proxies of their own) notify the model.
     */
    constexpr const char* view_model_chunk = R"lua(
local make_model = ...
local function wrap(data, model)
    local children = {}
    local proxy = {}
    setmetatable(proxy, {
        __view_data = data,
        __view_model = model,
        __index = function(_, key)
            local value = data[key]
            if type(value) ~= "table" then
                return value
            end
            local child = children[key]
            if child == nil or getmetatable(child).__view_data ~= value then
                child = wrap(value, model)
                children[key] = child
            end
            return child
        end,
        __newindex = function(_, key, value)
            local meta = type(value) == "table" and getmetatable(value)
            if meta and meta.__view_data then
                value = meta.__view_data
            end
            data[key] = value
            model:notify()
        end,
        __pairs = function()
            return next, data, nil
        end,
        __len = function()
            return #data
        end,
    })
    return proxy
end
return function(fields)
    local data = {}
    for key, value in pairs(fields or {}) do
        local meta = type(value) == "table" and getmetatable(value)
        data[key] = meta and meta.__view_data or value
    end
    return wrap(data, make_model(data))
end
)lua";

    /** @brief The model behind a proxy @c ui.view_model made; null for any other value. */
    std::shared_ptr<lua_view_model> view_model_of(const sol::object& value)
    {
        if (value.get_type() != sol::type::table)
        {
            return nullptr;
        }
        const sol::optional<sol::table> meta = value.as<sol::table>()[sol::metatable_key];
        if (!meta)
        {
            return nullptr;
        }
        const sol::optional<view_model_ref&> held = meta->raw_get<sol::optional<view_model_ref&>>("__view_model");
        return held ? held->model : nullptr;
    }

    std::uint8_t to_byte(float channel)
    {
        return static_cast<std::uint8_t>(std::lround(std::clamp(channel, 0.0f, 1.0f) * 255.0f));
    }

    assets::color to_color(const math::vec4& value)
    {
        return assets::color{to_byte(value.x), to_byte(value.y), to_byte(value.z), to_byte(value.w)};
    }

    math::vec4 from_color(const assets::color& value)
    {
        return math::vec4{static_cast<float>(value.r) / 255.0f,
                          static_cast<float>(value.g) / 255.0f,
                          static_cast<float>(value.b) / 255.0f,
                          static_cast<float>(value.a) / 255.0f};
    }

    // An anchor or pivot as a script gives it: a vec2 of fractions, or a name ("top_left", "center", ...).
    math::vec2 anchor_of(const sol::object& value, const char* what)
    {
        if (value.is<math::vec2>())
        {
            return value.as<math::vec2>();
        }
        if (value.get_type() == sol::type::string)
        {
            const std::string name = value.as<std::string>();
            const std::pair<const char*, math::vec2> named[] = {
                {"top_left", ui::anchor::top_left},
                {"top", ui::anchor::top},
                {"top_right", ui::anchor::top_right},
                {"left", ui::anchor::left},
                {"center", ui::anchor::center},
                {"right", ui::anchor::right},
                {"bottom_left", ui::anchor::bottom_left},
                {"bottom", ui::anchor::bottom},
                {"bottom_right", ui::anchor::bottom_right},
            };
            for (const auto& [anchor_name, anchor] : named)
            {
                if (name == anchor_name)
                {
                    return anchor;
                }
            }
            raise(std::string{"'"} + name + "' is not a named " + what +
                  " (top_left, top, top_right, left, center, right, bottom_left, bottom, bottom_right)");
        }
        raise(std::string{"a "} + what + " is a vec2 or a name such as \"top_left\"");
    }

    // Applies the layout and colour fields @p props names to @p element, a panel or a label.
    template<typename E>
    void apply_common(E& element, const sol::table& props)
    {
        if (const sol::object anchor = props["anchor"]; anchor.valid() && anchor.get_type() != sol::type::lua_nil)
        {
            element.set_anchor(anchor_of(anchor, "anchor"));
        }
        if (const sol::object pivot = props["pivot"]; pivot.valid() && pivot.get_type() != sol::type::lua_nil)
        {
            element.set_pivot(anchor_of(pivot, "pivot"));
        }
        if (const sol::optional<math::vec2> position = optional_field<math::vec2>(props, "position"))
        {
            element.set_position(*position);
        }
        if (const sol::optional<double> rotation = props["rotation"])
        {
            element.set_rotation(static_cast<float>(*rotation));
        }
        if (const sol::optional<math::vec4> color = props["color"])
        {
            element.set_color(to_color(*color));
        }
    }

    // The services of @p target's scene, with a renderer and a device to draw a widget through; an error otherwise.
    const runtime::engine_services& ui_services(const runtime::node& target)
    {
        const runtime::engine_services* services = runtime::services_of(target);
        // The window opens before the device and the renderer come up, and only in a running engine.
        if (services == nullptr || services->renderer == nullptr || services->gpu == nullptr ||
            services->assets == nullptr || services->window == nullptr || !services->window->is_open())
        {
            raise("node '" + label_of(target) + "' belongs to no scene of a running engine, so it cannot draw UI");
        }
        return *services;
    }

    void require_no_widget(runtime::node& target)
    {
        if (target.has_component<runtime::ui_element_component>())
        {
            raise("node '" + label_of(target) + "' already has a UI widget");
        }
    }

    widget_ref attach(runtime::node& target, std::unique_ptr<ui::element> element)
    {
        if (target.add_component(runtime::ui_element_component{std::move(element)}) == nullptr)
        {
            raise("node '" + label_of(target) + "' cannot hold a UI widget");
        }
        return widget_ref{runtime::scripting::make_node_ref(target)};
    }

    // Has the label on @p target show @p key's text in the current locale, and follow the locale from then on;
    // an empty key keeps the text it shows and stops following.
    void set_text_key(runtime::node& target, const std::string& key)
    {
        auto* component = target.get_component<runtime::ui_element_component>();
        if (component == nullptr || dynamic_cast<ui::label*>(component->get()) == nullptr)
        {
            raise("only a label has a text_key");
        }
        component->set_text_key(key);
        const runtime::engine_services* services = runtime::services_of(target);
        if (services != nullptr && services->localization != nullptr)
        {
            runtime::apply_text_key(*component, *services->localization);
        }
    }

    // The callbacks of the widget on @p node, created when missing.
    runtime::script_host::state::widget_callbacks& callbacks_of(runtime::script_host::state& host,
                                                                const runtime::node_handle& node)
    {
        const auto found = std::find_if(host.widgets.begin(),
                                        host.widgets.end(),
                                        [&node](const runtime::script_host::state::widget_callbacks& entry)
                                        { return entry.node == node; });
        if (found != host.widgets.end())
        {
            return *found;
        }
        host.widgets.push_back(runtime::script_host::state::widget_callbacks{node});
        return host.widgets.back();
    }

    // Whether the widget of @p target lies under the window point @p point: never one of a world panel's.
    bool under(const runtime::script_host::state& host, runtime::node& target, const math::vec2& point)
    {
        if (host.window == nullptr || !target.is_effective_active())
        {
            return false;
        }
        const auto* component = target.get_component<runtime::ui_element_component>();
        // A world panel's widget draws into its canvas, not on the screen the pointer points at.
        if (component == nullptr || component->get() == nullptr || component->canvas().valid())
        {
            return false;
        }
        const platform::window_extent logical = host.window->size();
        const platform::window_extent pixels = host.window->pixel_size();
        const math::vec2 window_size{static_cast<float>(logical.width), static_cast<float>(logical.height)};
        const math::vec2 pixel_size{static_cast<float>(pixels.width), static_cast<float>(pixels.height)};
        const ui::rect drawable = ui::drawable_rect(pixel_size);
        const math::vec2 at = ui::window_to_pixels(point, window_size, pixel_size);
        if (const auto* panel = component->get_as<ui::panel>())
        {
            return panel->contains(drawable, at);
        }
        if (const auto* label = component->get_as<ui::label>())
        {
            return label->contains(drawable, at);
        }
        return false;
    }

    // Where @p target's widget stands in the order the UI paints in; a node without one, or of no world, first.
    std::size_t paint_order(runtime::node& target)
    {
        const auto* component = target.get_component<runtime::ui_element_component>();
        const runtime::scene* scene = target.scene();
        if (component == nullptr || scene == nullptr || scene->world() == nullptr)
        {
            return 0;
        }
        const std::size_t position = scene->world()->ui_element_position(component->proxy());
        return position == static_cast<std::size_t>(-1) ? 0 : position;
    }

    // Calls @p function of @p owner with @p args, stopping @p owner on an error.
    void call_callback(runtime::script_host::state& host,
                       runtime::lua_behavior& owner,
                       const sol::object& function,
                       std::span<const sol::object> args,
                       const char* what)
    {
        if (owner.has_failed())
        {
            return;
        }
        runtime::lua_behavior* previous = host.running;
        host.running = &owner;
        std::string error;
        const bool succeeded = host.call_function(function, args, error);
        host.running = previous;
        if (!succeeded)
        {
            runtime::script_host::state::fail(owner, what, error);
        }
    }

    // Runs @p visit on each widget's callbacks, by node, over the list as it is now: a callback may add or remove
    // callbacks. Drops the entries whose node is gone.
    template<typename Visit>
    void each_widget(runtime::script_host::state& host, Visit visit)
    {
        std::erase_if(host.widgets,
                      [](const runtime::script_host::state::widget_callbacks& entry)
                      { return entry.node.get() == nullptr; });
        std::vector<runtime::node_handle> nodes;
        nodes.reserve(host.widgets.size());
        for (const auto& entry : host.widgets)
        {
            nodes.push_back(entry.node);
        }
        for (const runtime::node_handle& node : nodes)
        {
            runtime::node* target = node.get();
            const auto found = std::find_if(host.widgets.begin(),
                                            host.widgets.end(),
                                            [&node](const runtime::script_host::state::widget_callbacks& entry)
                                            { return entry.node == node; });
            if (target != nullptr && found != host.widgets.end())
            {
                visit(*target, *found);
            }
        }
    }

    // A UI input event as a handler of widget:on gets it, lent for the call (runtime/ui_events.hpp).
    void bind_ui_input(sol::table& types)
    {
        sol::usertype<runtime::ui_input> type = types.new_usertype<runtime::ui_input>("ui_input", sol::no_constructor);
        type["type"] = sol::readonly_property([](const runtime::ui_input& self)
                                              { return std::string{runtime::ui_input_name(self.type)}; });
        type["phase"] = sol::readonly_property(
            [](const runtime::ui_input& self) -> std::string
            {
                return self.phase == runtime::ui_phase::capture  ? "capture"
                       : self.phase == runtime::ui_phase::target ? "target"
                                                                 : "bubble";
            });
        type["target"] = sol::readonly_property([](const runtime::ui_input& self) { return self.target; });
        type["current"] = sol::readonly_property([](const runtime::ui_input& self) { return self.current; });
        type["x"] = sol::readonly_property([](const runtime::ui_input& self) { return self.position.x; });
        type["y"] = sol::readonly_property([](const runtime::ui_input& self) { return self.position.y; });
        type["dx"] = sol::readonly_property([](const runtime::ui_input& self) { return self.delta.x; });
        type["dy"] = sol::readonly_property([](const runtime::ui_input& self) { return self.delta.y; });
        type["pointer"] = sol::readonly_property([](const runtime::ui_input& self) { return self.pointer; });
        type["button"] = sol::readonly_property([](const runtime::ui_input& self) -> std::string
                                                { return core::mouse_button_name(self.button).value_or(""); });
        type["key"] = sol::readonly_property([](const runtime::ui_input& self) -> std::string
                                             { return core::key_name(self.key).value_or(""); });
        type["text"] = sol::readonly_property([](const runtime::ui_input& self) { return self.text; });
        type["stopped"] = sol::readonly_property([](const runtime::ui_input& self) { return self.stopped(); });
        type["default_prevented"] =
            sol::readonly_property([](const runtime::ui_input& self) { return self.default_prevented(); });
        type["stop"] =
            runtime::scripting::function_member(type.lua_state(), [](runtime::ui_input& self) { self.stop(); });
        type["prevent_default"] = runtime::scripting::function_member(
            type.lua_state(), [](runtime::ui_input& self) { self.prevent_default(); });
        type["capture_pointer"] = runtime::scripting::function_member(
            type.lua_state(), [](runtime::ui_input& self) { self.capture_pointer(); });
    }

    void bind_widget(sol::table& types, runtime::script_host::state* host)
    {
        bind_ui_input(types);
        sol::usertype<widget_ref> type = types.new_usertype<widget_ref>("widget", sol::no_constructor);
        type["valid"] = runtime::scripting::function_member(
            type.lua_state(),
            [](const widget_ref& self)
            {
                runtime::node* target = self.owner.get();
                const auto* component =
                    target != nullptr ? target->get_component<runtime::ui_element_component>() : nullptr;
                return component != nullptr && component->get() != nullptr;
            });
        type["node"] = sol::readonly_property([](const widget_ref& self) { return self.owner; });
        type["kind"] = sol::readonly_property(
            [](const widget_ref& self) -> std::string
            {
                if (self.panel() != nullptr)
                {
                    return "panel";
                }
                return self.label() != nullptr ? "label" : "element";
            });
        type["text"] = sol::property(
            [](const widget_ref& self)
            {
                if (const auto field = text_field_of(self))
                {
                    return field->first->text(*field->second);
                }
                return self.label("text").get_text();
            },
            [](const widget_ref& self, const std::string& text)
            {
                if (const auto field = text_field_of(self))
                {
                    field->first->set_text(*field->second, text);
                    return;
                }
                // Text set as it is stops following a text key, or the next change of locale would
                // replace it.
                ui::label& target = self.label("text");
                self.owner.resolve().get_component<runtime::ui_element_component>()->set_text_key({});
                target.set_text(text);
            });
        type["text_key"] = sol::property(
            [](const widget_ref& self)
            {
                self.label("text_key");
                return self.owner.resolve().get_component<runtime::ui_element_component>()->text_key();
            },
            [](const widget_ref& self, const std::string& key) { set_text_key(self.owner.resolve(), key); });
        type["rich"] = sol::property(
            [](const widget_ref& self) { return self.label("rich").is_rich(); },
            [](const widget_ref& self, bool rich)
            {
                ui::label& target = self.label("rich");
                target.set_rich(rich);
                target.set_prompt_resolver(runtime::ui_prompts(runtime::services_of(self.owner.resolve())));
                // A document's label takes its style's bold and italic faces and icon atlas as it turns rich.
                runtime::node& owner = self.owner.resolve();
                runtime::ui_document_state* document = runtime::find_ui_document(owner);
                runtime::ui_document_state::widget_entry* entry = document != nullptr ? document->find(owner) : nullptr;
                if (entry != nullptr)
                {
                    entry->styled_fonts.clear();
                    entry->icon_atlas_path.clear();
                    runtime::apply_ui_style(
                        *entry, entry->style, document->default_font, runtime::services_of(owner), entry->scale);
                }
            });
        type["font_size"] =
            sol::property([](const widget_ref& self) { return self.label("font_size").get_font_size(); },
                          [](const widget_ref& self, float size)
                          {
                              if (!(size > 0.0f))
                              {
                                  raise("a font size is positive");
                              }
                              self.label("font_size").set_font_size(size);
                          });
        type["width"] = sol::readonly_property([](const widget_ref& self) { return self.label("width").get_width(); });
        type["color"] = sol::property(
            [](const widget_ref& self)
            {
                if (const ui::panel* panel = self.panel())
                {
                    return from_color(panel->get_color());
                }
                return from_color(self.label("color").get_color());
            },
            [](const widget_ref& self, const math::vec4& color)
            {
                if (ui::panel* panel = self.panel())
                {
                    panel->set_color(to_color(color));
                    return;
                }
                self.label("color").set_color(to_color(color));
            });
        type["size"] =
            sol::property([](const widget_ref& self) { return self.panel("size").get_rect().size; },
                          [](const widget_ref& self, const math::vec2& size) { self.panel("size").set_size(size); });
        type["position"] = sol::property([](const widget_ref& self) { return self.rect().position; },
                                         [](const widget_ref& self, const math::vec2& position)
                                         {
                                             if (ui::panel* panel = self.panel())
                                             {
                                                 panel->set_position(position);
                                                 return;
                                             }
                                             self.label("position").set_position(position);
                                         });
        type["anchor"] = sol::property([](const widget_ref& self) { return self.rect().anchor_min; },
                                       [](const widget_ref& self, const sol::object& anchor)
                                       {
                                           const math::vec2 value = anchor_of(anchor, "anchor");
                                           if (ui::panel* panel = self.panel())
                                           {
                                               panel->set_anchor(value);
                                               return;
                                           }
                                           self.label("anchor").set_anchor(value);
                                       });
        type["pivot"] = sol::property([](const widget_ref& self) { return self.rect().pivot; },
                                      [](const widget_ref& self, const sol::object& pivot)
                                      {
                                          const math::vec2 value = anchor_of(pivot, "pivot");
                                          if (ui::panel* panel = self.panel())
                                          {
                                              panel->set_pivot(value);
                                              return;
                                          }
                                          self.label("pivot").set_pivot(value);
                                      });
        type["rotation"] = sol::property([](const widget_ref& self) { return self.rect().rotation; },
                                         [](const widget_ref& self, float radians)
                                         {
                                             if (ui::panel* panel = self.panel())
                                             {
                                                 panel->set_rotation(radians);
                                                 return;
                                             }
                                             self.label("rotation").set_rotation(radians);
                                         });
        // A clip is placed like a top-level widget: anchor, pivot, position and size, by default a 100 by 100 rect
        // centred on its anchor's top-left corner; nil draws the widget unclipped again.
        type["set_clip"] = runtime::scripting::function_member(
            type.lua_state(),
            [](const widget_ref& self, const sol::object& clip)
            {
                ui::element& element = self.resolve();
                if (clip.get_type() == sol::type::lua_nil)
                {
                    element.clear_clip();
                    return;
                }
                if (clip.get_type() != sol::type::table)
                {
                    raise("widget:set_clip takes a table (anchor, pivot, position, size), or nil for no clip");
                }
                const sol::table props = clip.as<sol::table>();
                math::vec2 anchor{0.0f, 0.0f};
                math::vec2 pivot{0.0f, 0.0f};
                if (const sol::object given = props["anchor"]; given.valid() && given.get_type() != sol::type::lua_nil)
                {
                    anchor = anchor_of(given, "anchor");
                }
                if (const sol::object given = props["pivot"]; given.valid() && given.get_type() != sol::type::lua_nil)
                {
                    pivot = anchor_of(given, "pivot");
                }
                const sol::optional<math::vec2> position = optional_field<math::vec2>(props, "position");
                const sol::optional<math::vec2> size = optional_field<math::vec2>(props, "size");
                element.set_clip(ui::layout_rect::anchored(anchor,
                                                           pivot,
                                                           position.value_or(math::vec2{0.0f, 0.0f}),
                                                           size.value_or(math::vec2{100.0f, 100.0f})));
            });
        // Classes and states: what the widget's document's stylesheets match it by.
        type["add_class"] = runtime::scripting::function_member(type.lua_state(),
                                                                [](const widget_ref& self, const std::string& name)
                                                                {
                                                                    auto [document, entry] = document_of(self);
                                                                    document->add_class(*entry, name);
                                                                });
        type["remove_class"] = runtime::scripting::function_member(type.lua_state(),
                                                                   [](const widget_ref& self, const std::string& name)
                                                                   {
                                                                       auto [document, entry] = document_of(self);
                                                                       document->remove_class(*entry, name);
                                                                   });
        type["has_class"] = runtime::scripting::function_member(
            type.lua_state(),
            [](const widget_ref& self, const std::string& name)
            {
                const auto* entry = document_of(self).second;
                return std::find(entry->classes.begin(), entry->classes.end(), name) != entry->classes.end();
            });
        type["set_state"] =
            runtime::scripting::function_member(type.lua_state(),
                                                [](const widget_ref& self, const std::string& name, bool on)
                                                {
                                                    auto [document, entry] = document_of(self);
                                                    document->set_state(*entry, state_of(name), on);
                                                });
        type["has_state"] = runtime::scripting::function_member(type.lua_state(),
                                                                [](const widget_ref& self, const std::string& name)
                                                                {
                                                                    const auto* entry = document_of(self).second;
                                                                    return (entry->states & state_of(name)) != 0;
                                                                });
        type["disabled"] = sol::property(
            [](const widget_ref& self) { return (document_of(self).second->states & ui::widget_state::disabled) != 0; },
            [](const widget_ref& self, bool disabled)
            {
                auto [document, entry] = document_of(self);
                document->set_state(*entry, ui::widget_state::disabled, disabled);
            });
        // A document widget's events, value and click, as the pointer drives them.
        type["on"] = runtime::scripting::function_member(
            type.lua_state(),
            [host](const widget_ref& self,
                   const std::string& event,
                   const sol::object& function,
                   sol::optional<bool> capture)
            {
                runtime::node& target = self.owner.resolve();
                auto [document, entry] = document_of(self);
                const std::optional<runtime::ui_input_type> input = runtime::ui_input_from_name(event);
                if (!runtime::ui_event_from_name(event) && !input)
                {
                    raise("'" + event +
                          "' is not a widget event (click, value_changed, bind, text_changed, submit, "
                          "or an input event such as pointer_down)");
                }
                if (host->running == nullptr)
                {
                    raise("a widget's handlers are set from a hook (on_start, say), so they have a behaviour to "
                          "belong to");
                }
                if (function.get_type() != sol::type::function)
                {
                    raise("widget:on takes an event's name and a function");
                }
                if (input)
                {
                    // An input event's listener, in the capture phase with capture set; the engine's listener list
                    // keeps a mark of it, so a press it listens for is the UI's.
                    entry->listeners.push_back(runtime::ui_input_listener{*input, capture.value_or(false), nullptr});
                    callbacks_of(*host, target.handle())
                        .handlers.push_back(runtime::script_host::state::widget_callbacks::handler{
                            std::string{runtime::ui_input_name(*input)},
                            function,
                            host->running,
                            capture.value_or(false)});
                    return;
                }
                callbacks_of(*host, target.handle())
                    .handlers.push_back(runtime::script_host::state::widget_callbacks::handler{
                        std::string{runtime::ui_event_name(*runtime::ui_event_from_name(event))},
                        function,
                        host->running});
            });
        type["open"] = runtime::scripting::function_member(type.lua_state(),
                                                           [](const widget_ref& self)
                                                           {
                                                               auto [document, entry] = document_of(self);
                                                               document->set_open(*entry, true);
                                                           });
        type["close"] = runtime::scripting::function_member(type.lua_state(),
                                                            [](const widget_ref& self)
                                                            {
                                                                auto [document, entry] = document_of(self);
                                                                document->set_open(*entry, false);
                                                            });
        type["is_open"] = sol::readonly_property(
            [](const widget_ref& self)
            {
                auto [document, entry] = document_of(self);
                return entry->kind == rendering_engine::ui::widget_kind::dialog ? document->value(*entry) >= 0.5f
                                                                                : entry->open;
            });
        // The keyboard is the engine's pointer's to give: a text field takes it, any other widget takes it away.
        const auto focus_pointer = [](const widget_ref& self) -> runtime::ui_pointer*
        {
            const runtime::engine_services* services = runtime::services_of(self.owner.resolve());
            return services != nullptr ? services->ui_pointer : nullptr;
        };
        type["focus"] = runtime::scripting::function_member(type.lua_state(),
                                                            [focus_pointer](const widget_ref& self)
                                                            {
                                                                const auto [document, entry] = document_of(self);
                                                                if (!runtime::ui_pointer::is_focusable(*entry))
                                                                {
                                                                    raise("only a control that shows and is not "
                                                                          "disabled takes the focus");
                                                                }
                                                                if (runtime::ui_pointer* pointer = focus_pointer(self))
                                                                {
                                                                    pointer->focus(self.owner.handle);
                                                                }
                                                            });
        type["blur"] =
            runtime::scripting::function_member(type.lua_state(),
                                                [focus_pointer](const widget_ref& self)
                                                {
                                                    runtime::ui_pointer* pointer = focus_pointer(self);
                                                    if (pointer != nullptr && pointer->focused() == self.owner.handle)
                                                    {
                                                        pointer->focus(runtime::node_handle{});
                                                    }
                                                });
        type["focused"] = sol::readonly_property(
            [focus_pointer](const widget_ref& self)
            {
                const runtime::ui_pointer* pointer = focus_pointer(self);
                return pointer != nullptr && pointer->focused() == self.owner.handle;
            });
        type["click"] = runtime::scripting::function_member(type.lua_state(),
                                                            [](const widget_ref& self)
                                                            {
                                                                auto [document, entry] = document_of(self);
                                                                document->click(*entry);
                                                            });
        type["scroll"] = sol::property(
            [](const widget_ref& self)
            {
                auto [document, entry] = document_of(self);
                return entry->scroll.offset;
            },
            [](const widget_ref& self, float offset)
            {
                auto [document, entry] = document_of(self);
                if (!rendering_engine::ui::is_scrollable(entry->kind))
                {
                    raise("only a scroll view or a list view scrolls");
                }
                document->scroll_to(*entry, offset);
            });
        type["items"] = sol::property(
            [](const widget_ref& self)
            {
                auto [document, entry] = document_of(self);
                const ui::widget* source = ui::find_widget(document->doc, entry->name);
                return source != nullptr ? source->items.value_or(0) : 0;
            },
            [](const widget_ref& self, int items)
            {
                auto [document, entry] = document_of(self);
                if (entry->kind != ui::widget_kind::list_view || items < 0)
                {
                    raise("a list view's items are a count of them");
                }
                document->set_items(*entry, items);
            });
        type["value"] = sol::property(
            [](const widget_ref& self)
            {
                auto [document, entry] = document_of(self);
                return document->value(*entry);
            },
            [](const widget_ref& self, float value)
            {
                auto [document, entry] = document_of(self);
                document->set_value(*entry, value);
            });
        // Callbacks: a function, or nil to clear it. They belong to the behaviour whose hook sets them.
        const auto set_callback = [host](const widget_ref& self, const sol::object& function, bool click)
        {
            runtime::node& target = self.owner.resolve();
            if (host->running == nullptr)
            {
                raise("a widget's callbacks are set from a hook (on_start, say), so they have a behaviour to "
                      "belong to");
            }
            if (function.get_type() != sol::type::function && function.get_type() != sol::type::lua_nil)
            {
                raise("a widget callback is a function, or nil to clear it");
            }
            runtime::script_host::state::widget_callbacks& entry = callbacks_of(*host, target.handle());
            sol::object& slot = click ? entry.on_click : entry.on_hover;
            runtime::lua_behavior*& owner = click ? entry.click_owner : entry.hover_owner;
            slot = function;
            owner = function.get_type() == sol::type::function ? host->running : nullptr;
            if (!click)
            {
                entry.hovered = false;
            }
        };
        type["on_click"] =
            runtime::scripting::function_member(type.lua_state(),
                                                [set_callback](const widget_ref& self, const sol::object& function)
                                                { set_callback(self, function, true); });
        type["on_hover"] =
            runtime::scripting::function_member(type.lua_state(),
                                                [set_callback](const widget_ref& self, const sol::object& function)
                                                { set_callback(self, function, false); });
        type[sol::meta_function::equal_to] = [](const widget_ref& a, const widget_ref& b)
        { return a.owner.handle == b.owner.handle; };
    }
} // namespace

void runtime::scripting::bind_ui(script_host::state& host)
{
    script_host::state* owner = &host;
    sol::table types = host.lua.registry()["alphaengine.script_types"];
    bind_widget(types, owner);
    sol::usertype<node_ref> node_type = types["node"];

    sol::usertype<ui_ref> ui_type = types.new_usertype<ui_ref>("ui_document", sol::no_constructor);
    ui_type["widget"] =
        runtime::scripting::function_member(ui_type.lua_state(),
                                            [](const ui_ref& self, const std::string& name) -> sol::optional<widget_ref>
                                            {
                                                runtime::node* target = self.instance->find(name);
                                                if (target == nullptr || self.instance->element(name) == nullptr)
                                                {
                                                    return sol::nullopt;
                                                }
                                                return widget_ref{runtime::scripting::make_node_ref(*target)};
                                            });
    ui_type["node"] =
        runtime::scripting::function_member(ui_type.lua_state(),
                                            [](const ui_ref& self, const std::string& name) -> sol::optional<node_ref>
                                            {
                                                runtime::node* target = self.instance->find(name);
                                                if (target == nullptr)
                                                {
                                                    return sol::nullopt;
                                                }
                                                return runtime::scripting::make_node_ref(*target);
                                            });
    ui_type["names"] = runtime::scripting::function_member(ui_type.lua_state(),
                                                           [](const ui_ref& self, sol::this_state state)
                                                           {
                                                               sol::table names = sol::state_view{state}.create_table();
                                                               for (const auto& [name, handle] : self.instance->widgets)
                                                               {
                                                                   names.add(name);
                                                               }
                                                               return names;
                                                           });

    // ui:play(name [, {speed, reverse, loop, on_event, on_finished}]): plays the document's animation on real time.
    ui_type["play"] = runtime::scripting::function_member(
        ui_type.lua_state(),
        [owner](const ui_ref& self, const std::string& name, sol::optional<sol::table> options)
        {
            ui::ui_play_options play;
            std::function<void(const std::string&)> on_event;
            std::function<void()> on_finished;
            if (options)
            {
                play.speed = options->get_or("speed", 1.0f);
                play.reverse = options->get_or("reverse", false);
                if (const sol::optional<bool> loop = (*options)["loop"])
                {
                    play.loop = *loop;
                }
                if (const sol::optional<sol::protected_function> handler = (*options)["on_event"])
                {
                    auto held = std::make_shared<lua_handler>(*owner, *handler);
                    on_event = [held](const std::string& event) { held->call("an animation's on_event", &event); };
                }
                if (const sol::optional<sol::protected_function> handler = (*options)["on_finished"])
                {
                    auto held = std::make_shared<lua_handler>(*owner, *handler);
                    on_finished = [held]() { held->call("an animation's on_finished", nullptr); };
                }
            }
            return self.instance->play(name, play, std::move(on_event), std::move(on_finished));
        });
    ui_type["stop"] = runtime::scripting::function_member(
        ui_type.lua_state(), [](const ui_ref& self, const std::string& name) { return self.instance->stop(name); });
    ui_type["is_playing"] = runtime::scripting::function_member(ui_type.lua_state(),
                                                                [](const ui_ref& self, const std::string& name)
                                                                { return self.instance->is_playing(name); });
    ui_type["load_animations"] =
        runtime::scripting::function_member(ui_type.lua_state(),
                                            [](const ui_ref& self, const std::string& path)
                                            {
                                                std::string error;
                                                if (!self.instance->load_animations(path, error))
                                                {
                                                    raise(error);
                                                }
                                            });
    // ui:set_view_model(model): binds the document's widgets to a ui.view_model (nil unbinds them).
    ui_type["set_view_model"] = runtime::scripting::function_member(
        ui_type.lua_state(),
        [](const ui_ref& self, const sol::object& model)
        {
            std::shared_ptr<lua_view_model> held = view_model_of(model);
            if (held == nullptr && model.valid() && model.get_type() != sol::type::lua_nil)
            {
                raise("set_view_model takes a model ui.view_model made, or nil");
            }
            self.instance->set_view_model(std::move(held));
        });
    ui_type["set_theme"] =
        runtime::scripting::function_member(ui_type.lua_state(),
                                            [](const ui_ref& self, const sol::optional<std::string>& path)
                                            {
                                                std::string error;
                                                if (!self.instance->set_theme(path.value_or(std::string{}), error))
                                                {
                                                    raise(error);
                                                }
                                            });
    // node:load_ui(path [, {font = ...}]): the UI document's widgets as nodes under this one, by name.
    node_type["load_ui"] = runtime::scripting::function_member(
        node_type.lua_state(),
        [](const node_ref& self, const std::string& path, sol::optional<sol::table> options)
        {
            runtime::node& target = self.resolve();
            runtime::scene* scene = target.scene();
            if (scene == nullptr)
            {
                raise("node '" + label_of(target) + "' belongs to no scene, so it cannot hold a UI document");
            }
            std::string error;
            const std::optional<ui::document> doc = runtime::load_ui_document(path, error);
            if (!doc)
            {
                raise(error);
            }
            runtime::ui_instantiate_options settings;
            if (options)
            {
                if (const sol::optional<std::string> font = (*options)["font"])
                {
                    settings.font = *font;
                }
            }
            settings.source = path;
            return ui_ref{
                std::make_shared<runtime::ui_instance>(runtime::instantiate_ui(*scene, &target, *doc, settings))};
        });

    // node:ui_panel(): the world panel on this node, or nil.
    node_type["ui_panel"] =
        runtime::scripting::function_member(node_type.lua_state(),
                                            [](const node_ref& self) -> sol::optional<ui_panel_ref>
                                            {
                                                if (!self.resolve().has_component<runtime::ui_panel_component>())
                                                {
                                                    return sol::nullopt;
                                                }
                                                return ui_panel_ref{self};
                                            });
    sol::usertype<ui_panel_ref> panel_type = types.new_usertype<ui_panel_ref>("ui_panel", sol::no_constructor);
    panel_type["document"] =
        sol::property([](const ui_panel_ref& self) { return self.resolve().document; },
                      [](const ui_panel_ref& self, const std::string& value) { self.resolve().document = value; });
    panel_type["width"] = sol::property([](const ui_panel_ref& self) { return self.resolve().width; },
                                        [](const ui_panel_ref& self, int value)
                                        { self.resolve().width = static_cast<uint32_t>(std::max(value, 1)); });
    panel_type["height"] = sol::property([](const ui_panel_ref& self) { return self.resolve().height; },
                                         [](const ui_panel_ref& self, int value)
                                         { self.resolve().height = static_cast<uint32_t>(std::max(value, 1)); });
    panel_type["size"] = sol::property([](const ui_panel_ref& self) { return self.resolve().size; },
                                       [](const ui_panel_ref& self, float value)
                                       {
                                           if (!(value > 0.0f))
                                           {
                                               raise("a ui_panel's size is a width in metres above 0");
                                           }
                                           self.resolve().size = value;
                                       });
    panel_type["scale"] = sol::property([](const ui_panel_ref& self) { return self.resolve().scale; },
                                        [](const ui_panel_ref& self, float value)
                                        {
                                            if (!(value > 0.0f))
                                            {
                                                raise("a ui_panel's scale is pixels per point above 0");
                                            }
                                            self.resolve().scale = value;
                                        });
    panel_type["font"] =
        sol::property([](const ui_panel_ref& self) { return self.resolve().font; },
                      [](const ui_panel_ref& self, const std::string& value) { self.resolve().font = value; });
    panel_type["lit"] = sol::property([](const ui_panel_ref& self) { return self.resolve().lit; },
                                      [](const ui_panel_ref& self, bool value) { self.resolve().lit = value; });
    panel_type["two_sided"] =
        sol::property([](const ui_panel_ref& self) { return self.resolve().two_sided; },
                      [](const ui_panel_ref& self, bool value) { self.resolve().two_sided = value; });
    panel_type["background"] =
        sol::property([](const ui_panel_ref& self) { return self.resolve().background; },
                      [](const ui_panel_ref& self, const math::vec4& value) { self.resolve().background = value; });
    panel_type["world_size"] =
        sol::readonly_property([](const ui_panel_ref& self) { return self.resolve().world_size(); });
    // panel:ui(): the document the panel shows, its widgets by name; nil before it is built.
    panel_type["ui"] = runtime::scripting::function_member(panel_type.lua_state(),
                                                           [](const ui_panel_ref& self) -> sol::optional<ui_ref>
                                                           {
                                                               const std::shared_ptr<runtime::ui_instance>& instance =
                                                                   self.resolve().instance();
                                                               if (instance == nullptr)
                                                               {
                                                                   return sol::nullopt;
                                                               }
                                                               return ui_ref{instance};
                                                           });
    // panel:activate() / panel:deactivate(): the focus and the navigation move in the panel, or back on the screen;
    // panel.active: whether they do. They draw nothing, so they need the engine's pointer and scenes alone.
    const auto panel_pointer = [](const ui_panel_ref& self) -> std::pair<runtime::ui_pointer*, runtime::scene_manager*>
    {
        const engine_services* services = runtime::services_of(self.owner.resolve());
        if (services == nullptr || services->ui_pointer == nullptr || services->scenes == nullptr)
        {
            raise("a ui_panel's activation needs a scene of an engine");
        }
        return {services->ui_pointer, services->scenes};
    };
    panel_type["activate"] =
        runtime::scripting::function_member(panel_type.lua_state(),
                                            [panel_pointer](const ui_panel_ref& self) -> bool
                                            {
                                                const runtime::node* root = self.resolve().widgets_root();
                                                if (root == nullptr)
                                                {
                                                    raise("a ui_panel without widgets cannot be activated");
                                                }
                                                auto [pointer, scenes] = panel_pointer(self);
                                                return pointer->activate_panel(*scenes, root->handle());
                                            });
    panel_type["deactivate"] =
        runtime::scripting::function_member(panel_type.lua_state(),
                                            [panel_pointer](const ui_panel_ref& self)
                                            {
                                                const runtime::node* root = self.resolve().widgets_root();
                                                auto [pointer, scenes] = panel_pointer(self);
                                                if (root != nullptr && pointer->active_panel().get() == root)
                                                {
                                                    pointer->activate_panel(*scenes, runtime::node_handle{});
                                                }
                                            });
    panel_type["active"] = sol::readonly_property(
        [](const ui_panel_ref& self)
        {
            const runtime::node* root = self.resolve().widgets_root();
            const engine_services* services = runtime::services_of(self.owner.resolve());
            return root != nullptr && root->is_effective_active() && services != nullptr &&
                   services->ui_pointer != nullptr && services->ui_pointer->active_panel().get() == root;
        });
    // panel:rebuild(): builds the panel again from its settings as they are now.
    panel_type["rebuild"] = runtime::scripting::function_member(
        panel_type.lua_state(), [](const ui_panel_ref& self) { self.resolve().rebuild(self.owner.resolve()); });

    // node:ui_anchor(): the document anchored to this node's place on the screen, or nil.
    node_type["ui_anchor"] =
        runtime::scripting::function_member(node_type.lua_state(),
                                            [](const node_ref& self) -> sol::optional<ui_anchor_ref>
                                            {
                                                if (!self.resolve().has_component<runtime::ui_anchor_component>())
                                                {
                                                    return sol::nullopt;
                                                }
                                                return ui_anchor_ref{self};
                                            });
    sol::usertype<ui_anchor_ref> anchor_type = types.new_usertype<ui_anchor_ref>("ui_anchor", sol::no_constructor);
    anchor_type["pivot"] =
        sol::property([](const ui_anchor_ref& self) { return self.resolve().pivot; },
                      [](const ui_anchor_ref& self, const math::vec2& value) { self.resolve().pivot = value; });
    anchor_type["offset"] =
        sol::property([](const ui_anchor_ref& self) { return self.resolve().offset; },
                      [](const ui_anchor_ref& self, const math::vec3& value) { self.resolve().offset = value; });
    anchor_type["reference_distance"] =
        sol::property([](const ui_anchor_ref& self) { return self.resolve().settings.reference_distance; },
                      [](const ui_anchor_ref& self, float value)
                      { self.resolve().settings.reference_distance = std::max(value, 0.0f); });
    anchor_type["max_distance"] = sol::property(
        [](const ui_anchor_ref& self) { return self.resolve().settings.max_distance; },
        [](const ui_anchor_ref& self, float value) { self.resolve().settings.max_distance = std::max(value, 0.0f); });
    anchor_type["clamp_to_edge"] =
        sol::property([](const ui_anchor_ref& self) { return self.resolve().settings.clamp_to_edge; },
                      [](const ui_anchor_ref& self, bool value) { self.resolve().settings.clamp_to_edge = value; });
    anchor_type["occlusion"] = sol::property(
        [](const ui_anchor_ref& self)
        { return std::string{self.resolve().occlusion == runtime::ui_anchor_occlusion::physics ? "physics" : "none"}; },
        [](const ui_anchor_ref& self, const std::string& value)
        {
            if (value != "none" && value != "physics")
            {
                raise("a ui_anchor's occlusion is \"none\" or \"physics\", not \"" + value + "\"");
            }
            self.resolve().occlusion =
                value == "physics" ? runtime::ui_anchor_occlusion::physics : runtime::ui_anchor_occlusion::none;
        });
    anchor_type["visible"] =
        sol::readonly_property([](const ui_anchor_ref& self) { return self.resolve().projection().visible; });
    anchor_type["clamped"] =
        sol::readonly_property([](const ui_anchor_ref& self) { return self.resolve().projection().clamped; });
    anchor_type["occluded"] =
        sol::readonly_property([](const ui_anchor_ref& self) { return self.resolve().occluded(); });
    anchor_type["scale"] =
        sol::readonly_property([](const ui_anchor_ref& self) { return self.resolve().projection().scale; });
    anchor_type["opacity"] = sol::readonly_property([](const ui_anchor_ref& self) { return self.resolve().opacity(); });
    anchor_type["screen_point"] =
        sol::readonly_property([](const ui_anchor_ref& self) { return self.resolve().projection().point; });
    // anchor:ui(): the document it shows, its widgets by name; nil before it is built.
    anchor_type["ui"] = runtime::scripting::function_member(anchor_type.lua_state(),
                                                            [](const ui_anchor_ref& self) -> sol::optional<ui_ref>
                                                            {
                                                                const std::shared_ptr<runtime::ui_instance>& instance =
                                                                    self.resolve().instance();
                                                                if (instance == nullptr)
                                                                {
                                                                    return sol::nullopt;
                                                                }
                                                                return ui_ref{instance};
                                                            });
    // anchor:rebuild(): builds its widgets again from its document.
    anchor_type["rebuild"] = runtime::scripting::function_member(
        anchor_type.lua_state(), [](const ui_anchor_ref& self) { self.resolve().rebuild(self.owner.resolve()); });

    node_type["add_panel"] = runtime::scripting::function_member(
        node_type.lua_state(),
        [](const node_ref& self, sol::optional<sol::table> props)
        {
            runtime::node& target = self.resolve();
            require_no_widget(target);
            const engine_services& services = ui_services(target);
            math::vec2 size{100.0f, 100.0f};
            if (props)
            {
                if (const sol::optional<math::vec2> given = optional_field<math::vec2>(*props, "size"))
                {
                    size = *given;
                }
            }
            auto panel = std::make_unique<ui::panel>(*services.gpu, &services.renderer->get_ui_material(), size);
            if (props)
            {
                apply_common(*panel, *props);
            }
            return attach(target, std::move(panel));
        });
    node_type["add_label"] = runtime::scripting::function_member(
        node_type.lua_state(),
        [](const node_ref& self, const sol::table& props)
        {
            runtime::node& target = self.resolve();
            require_no_widget(target);
            const engine_services& services = ui_services(target);
            const sol::object font_value = props["font"];
            sol::optional<std::string> font;
            if (font_value.is<runtime::scripting::asset_handle>())
            {
                const auto& handle = font_value.as<const runtime::scripting::asset_handle&>();
                if (handle.kind != "font")
                {
                    raise("a label's 'font' is a font, not a " + handle.kind);
                }
                font = handle.reference;
            }
            else if (font_value.get_type() == sol::type::string)
            {
                font = font_value.as<std::string>();
            }
            else if (font_value.valid() && font_value.get_type() != sol::type::lua_nil)
            {
                raise("a label's 'font' is a font file's path or a font asset");
            }
            if (!font)
            {
                // The engine's built-in font, for a label that names none.
                font = std::string{assets::default_font_path};
            }
            const float font_size = static_cast<float>(props.get_or("font_size", 16.0));
            if (!(font_size > 0.0f))
            {
                raise("a font size is positive");
            }
            std::shared_ptr<rendering_engine::font_asset> face;
            try
            {
                face = services.assets->load_font(*font);
            }
            catch (const std::exception& error)
            {
                raise("font '" + *font + "' did not load: " + error.what());
            }
            // A label with a text key is laid out once, with the key's text.
            const sol::optional<std::string> key = optional_field<std::string>(props, "text_key");
            std::string text = props.get_or<std::string>("text", "");
            if (key && !key->empty() && services.localization != nullptr)
            {
                text = services.localization->text(*key);
            }
            auto label = std::make_unique<ui::label>(
                std::move(face), &services.renderer->get_ui_text_material(), font_size, text);
            apply_common(*label, props);
            widget_ref widget = attach(target, std::move(label));
            if (key)
            {
                set_text_key(target, *key);
            }
            return widget;
        });
    node_type["ui"] =
        runtime::scripting::function_member(node_type.lua_state(),
                                            [](const node_ref& self) -> sol::optional<widget_ref>
                                            {
                                                const auto* component =
                                                    self.resolve().get_component<runtime::ui_element_component>();
                                                if (component == nullptr || component->get() == nullptr)
                                                {
                                                    return sol::nullopt;
                                                }
                                                return widget_ref{self};
                                            });

    if (host.events == nullptr)
    {
        return;
    }
    host.bus_subscriptions.push_back(host.events->subscribe<core::mouse_move>(
        [owner](const core::mouse_move& event)
        {
            const math::vec2 point{event.m_x, event.m_y};
            each_widget(*owner,
                        [&](runtime::node& target, script_host::state::widget_callbacks& entry)
                        {
                            if (entry.hover_owner == nullptr)
                            {
                                return;
                            }
                            const bool hovered = under(*owner, target, point);
                            if (hovered == entry.hovered)
                            {
                                return;
                            }
                            entry.hovered = hovered;
                            const sol::object function = entry.on_hover;
                            lua_behavior* behavior = entry.hover_owner;
                            const sol::object args[] = {sol::make_object(owner->lua, hovered)};
                            call_callback(*owner, *behavior, function, args, "a widget's on_hover");
                        });
        }));
    host.bus_subscriptions.push_back(host.events->subscribe<core::mouse_key_down>(
        [owner](const core::mouse_key_down& event)
        {
            if (event.m_key_code != core::mouse_key_code::left)
            {
                return;
            }
            // The click goes to the topmost widget under the pointer that has an on_click: the one painted last.
            const math::vec2 point{event.m_x, event.m_y};
            runtime::node_handle topmost;
            std::size_t topmost_order = 0;
            each_widget(*owner,
                        [&](runtime::node& target, script_host::state::widget_callbacks& entry)
                        {
                            if (entry.click_owner == nullptr || !under(*owner, target, point))
                            {
                                return;
                            }
                            const std::size_t order = paint_order(target);
                            if (topmost.get() == nullptr || order >= topmost_order)
                            {
                                topmost = entry.node;
                                topmost_order = order;
                            }
                        });
            each_widget(*owner,
                        [&](runtime::node&, script_host::state::widget_callbacks& entry)
                        {
                            if (entry.node != topmost || entry.click_owner == nullptr)
                            {
                                return;
                            }
                            const sol::object function = entry.on_click;
                            lua_behavior* behavior = entry.click_owner;
                            call_callback(*owner, *behavior, function, {}, "a widget's on_click");
                        });
        }));
    // The UI's input from code: what the navigation actions, the keyboard and the pointer do.
    sol::table ui_table = host.lua.create_named_table("ui");
    const auto pointer_of = [owner]() -> runtime::ui_pointer&
    {
        if (owner->services == nullptr || owner->services->ui_pointer == nullptr || owner->services->scenes == nullptr)
        {
            raise("the UI's input needs a running engine");
        }
        return *owner->services->ui_pointer;
    };
    ui_table.set_function("navigate",
                          [owner, pointer_of](const std::string& direction)
                          {
                              runtime::ui_pointer& pointer = pointer_of();
                              runtime::scene_manager& scenes = *owner->services->scenes;
                              if (direction == "next" || direction == "previous")
                              {
                                  return pointer.focus_next(scenes, direction == "next");
                              }
                              const core::math::vec2 step = direction == "up"      ? core::math::vec2{0.0f, -1.0f}
                                                            : direction == "down"  ? core::math::vec2{0.0f, 1.0f}
                                                            : direction == "left"  ? core::math::vec2{-1.0f, 0.0f}
                                                            : direction == "right" ? core::math::vec2{1.0f, 0.0f}
                                                                                   : core::math::vec2{0.0f, 0.0f};
                              if (step.x == 0.0f && step.y == 0.0f)
                              {
                                  raise("ui.navigate takes \"up\", \"down\", \"left\", \"right\", \"next\" or "
                                        "\"previous\"");
                              }
                              return pointer.navigate(scenes, step);
                          });
    ui_table.set_function("submit", [pointer_of]() { return pointer_of().submit(); });
    ui_table.set_function("cancel", [owner, pointer_of]() { return pointer_of().cancel(*owner->services->scenes); });
    ui_table.set_function("click",
                          [owner, pointer_of](float x, float y)
                          {
                              runtime::ui_pointer& pointer = pointer_of();
                              if (owner->services->window == nullptr || !owner->services->window->is_open())
                              {
                                  raise("ui.click needs a window");
                              }
                              const platform::window_extent pixels = owner->services->window->pixel_size();
                              const core::math::vec2 drawable{static_cast<float>(pixels.width),
                                                              static_cast<float>(pixels.height)};
                              pointer.press(*owner->services->scenes, core::math::vec2{x, y}, drawable);
                              pointer.release(*owner->services->scenes, core::math::vec2{x, y}, drawable);
                          });
    // The pointer in the world: what the camera's ray follows, and a ray's pointer, a gaze's or a hand's.
    ui_table.set_function("set_world_pointer",
                          [pointer_of](const std::string& mode)
                          {
                              runtime::ui_pointer& pointer = pointer_of();
                              if (mode == "pointer")
                              {
                                  pointer.set_world_pointer(runtime::ui_world_pointer_mode::pointer);
                              }
                              else if (mode == "crosshair")
                              {
                                  pointer.set_world_pointer(runtime::ui_world_pointer_mode::crosshair);
                              }
                              else if (mode == "off")
                              {
                                  pointer.set_world_pointer(runtime::ui_world_pointer_mode::off);
                              }
                              else
                              {
                                  raise("ui.set_world_pointer takes \"pointer\", \"crosshair\" or \"off\"");
                              }
                          });
    ui_table.set_function("world_pointer",
                          [pointer_of]() -> std::string
                          {
                              switch (pointer_of().world_pointer())
                              {
                              case runtime::ui_world_pointer_mode::crosshair:
                                  return "crosshair";
                              case runtime::ui_world_pointer_mode::off:
                                  return "off";
                              case runtime::ui_world_pointer_mode::pointer:
                                  break;
                              }
                              return "pointer";
                          });
    const auto ray_of = [](const math::dvec3& origin, const math::vec3& direction)
    {
        const float length = std::sqrt(math::dot(direction, direction));
        if (!(length > 0.0f))
        {
            raise("a ray's direction must not be zero");
        }
        return math::dray{origin, direction / length};
    };
    ui_table.set_function("move_ray",
                          [owner, pointer_of, ray_of](const math::dvec3& origin, const math::vec3& direction)
                          { pointer_of().move_ray(*owner->services->scenes, ray_of(origin, direction)); });
    ui_table.set_function("press_ray",
                          [owner, pointer_of, ray_of](const math::dvec3& origin, const math::vec3& direction)
                          { pointer_of().press_ray(*owner->services->scenes, ray_of(origin, direction)); });
    ui_table.set_function("release_ray",
                          [owner, pointer_of, ray_of](const math::dvec3& origin, const math::vec3& direction)
                          { pointer_of().release_ray(*owner->services->scenes, ray_of(origin, direction)); });
    // ui.click_ray(origin, direction): presses and releases along the ray; the world panel it met, or nil.
    ui_table.set_function("click_ray",
                          [owner, pointer_of, ray_of](const math::dvec3& origin,
                                                      const math::vec3& direction) -> sol::optional<ui_panel_ref>
                          {
                              runtime::ui_pointer& pointer = pointer_of();
                              const math::dray ray = ray_of(origin, direction);
                              pointer.press_ray(*owner->services->scenes, ray);
                              const runtime::node_handle panel = pointer.pointer_panel();
                              pointer.release_ray(*owner->services->scenes, ray);
                              runtime::node* root = panel.get();
                              if (root == nullptr || root->parent() == nullptr)
                              {
                                  return sol::nullopt;
                              }
                              return ui_panel_ref{runtime::scripting::make_node_ref(*root->parent())};
                          });
    ui_table.set_function(
        "push_screen",
        [owner](const std::string& path, sol::optional<sol::table> options) -> ui_ref
        {
            if (owner->services == nullptr || owner->services->ui_screens == nullptr)
            {
                raise("ui.push_screen needs a running engine");
            }
            const bool modal = options ? options->get_or("modal", true) : true;
            std::string error;
            std::shared_ptr<runtime::ui_instance> instance = owner->services->ui_screens->push_file(path, modal, error);
            if (instance == nullptr)
            {
                raise("ui.push_screen: " + (error.empty() ? std::string{"no scene to push into"} : error));
            }
            return ui_ref{std::move(instance)};
        });
    {
        sol::usertype<view_model_ref> model_type =
            types.new_usertype<view_model_ref>("ui_view_model", sol::no_constructor);
        model_type["notify"] = [](const view_model_ref& self) { self.model->notify(); };
        const std::weak_ptr<int> alive = host.alive;
        sol::load_result chunk = host.lua.load(view_model_chunk, "=ui.view_model");
        if (!chunk.valid())
        {
            const sol::error error = chunk;
            throw std::runtime_error{std::string{"ui.view_model did not load: "} + error.what()};
        }
        const sol::protected_function make_proxy_factory = chunk;
        const sol::protected_function_result made = make_proxy_factory(sol::make_object(
            host.lua,
            [alive](const sol::table& data) { return view_model_ref{std::make_shared<lua_view_model>(data, alive)}; }));
        if (!made.valid())
        {
            const sol::error error = made;
            throw std::runtime_error{std::string{"ui.view_model did not load: "} + error.what()};
        }
        ui_table["view_model"] = made.get<sol::function>();
    }
    ui_table.set_function("set_reduced_motion", [](bool reduced) { runtime::set_ui_reduced_motion(reduced); });
    ui_table.set_function("reduced_motion", []() { return runtime::ui_reduced_motion(); });
    ui_table.set_function("accessibility_tree",
                          [owner](sol::this_state state) -> sol::table
                          {
                              if (owner->services == nullptr || owner->services->scenes == nullptr)
                              {
                                  raise("ui.accessibility_tree needs a running engine");
                              }
                              const runtime::accessibility_tree tree = runtime::collect_accessibility_tree(
                                  *owner->services->scenes, owner->services->ui_screens, owner->services->localization);
                              sol::state_view lua{state};
                              // An id is the 64 bits of the node's, as a Lua integer.
                              const auto id_of = [&tree](std::size_t index)
                              { return static_cast<lua_Integer>(tree.nodes[index].id); };
                              const auto ids_of = [&](const std::vector<std::size_t>& indices)
                              {
                                  sol::table out = lua.create_table(static_cast<int>(indices.size()), 0);
                                  for (std::size_t slot = 0; slot < indices.size(); ++slot)
                                  {
                                      out[slot + 1] = id_of(indices[slot]);
                                  }
                                  return out;
                              };
                              sol::table nodes = lua.create_table(static_cast<int>(tree.nodes.size()), 0);
                              sol::table by_widget = lua.create_table();
                              sol::table by_id = lua.create_table();
                              std::set<std::string, std::less<>> named;
                              for (std::size_t index = 0; index < tree.nodes.size(); ++index)
                              {
                                  const runtime::accessibility_node& node = tree.nodes[index];
                                  sol::table entry = lua.create_table();
                                  entry["id"] = id_of(index);
                                  entry["role"] = std::string{runtime::accessibility_role_name(node.role)};
                                  entry["name"] = node.name;
                                  entry["description"] = node.description;
                                  entry["value"] = node.value;
                                  if (node.has_range)
                                  {
                                      entry["number"] = node.number;
                                      entry["min"] = node.min;
                                      entry["max"] = node.max;
                                      entry["step"] = node.step;
                                  }
                                  entry["disabled"] = node.disabled;
                                  entry["focused"] = node.focused;
                                  entry["selected"] = node.selected;
                                  entry["checked"] = node.checked;
                                  entry["expanded"] = node.expanded;
                                  entry["focusable"] = node.focusable;
                                  entry["widget"] = node.widget;
                                  if (node.parent != runtime::accessibility_node::npos)
                                  {
                                      entry["parent"] = id_of(node.parent);
                                  }
                                  entry["children"] = ids_of(node.children);
                                  nodes[index + 1] = entry;
                                  by_id[id_of(index)] = entry;
                                  if (named.insert(node.widget).second)
                                  {
                                      by_widget[node.widget] = entry;
                                  }
                              }
                              sol::table out = lua.create_table();
                              out["nodes"] = nodes;
                              out["by_widget"] = by_widget;
                              out["by_id"] = by_id;
                              out["roots"] = ids_of(tree.roots);
                              out["focus_order"] = ids_of(tree.focus_order);
                              if (tree.focused != runtime::accessibility_node::npos)
                              {
                                  out["focused"] = id_of(tree.focused);
                              }
                              out["revision"] = static_cast<lua_Integer>(tree.revision);
                              return out;
                          });
    ui_table.set_function("pop_screen",
                          [owner]() {
                              return owner->services != nullptr && owner->services->ui_screens != nullptr &&
                                     owner->services->ui_screens->pop();
                          });
    ui_table.set_function("focused",
                          [pointer_of]() -> sol::optional<widget_ref>
                          {
                              runtime::node* target = pointer_of().focused().get();
                              if (target == nullptr)
                              {
                                  return sol::nullopt;
                              }
                              return widget_ref{runtime::scripting::make_node_ref(*target)};
                          });
    host.bus_subscriptions.push_back(host.events->subscribe<runtime::ui_input_dispatch>(
        [owner](const runtime::ui_input_dispatch& dispatched)
        {
            runtime::ui_input& event = *dispatched.event;
            const std::string name{runtime::ui_input_name(event.type)};
            each_widget(*owner,
                        [&](runtime::node&, script_host::state::widget_callbacks& entry)
                        {
                            if (entry.node != event.current_node)
                            {
                                return;
                            }
                            const std::vector<script_host::state::widget_callbacks::handler> handlers = entry.handlers;
                            for (const auto& handler : handlers)
                            {
                                if (handler.event != name || handler.owner == nullptr ||
                                    (event.phase != runtime::ui_phase::target &&
                                     handler.capture != (event.phase == runtime::ui_phase::capture)))
                                {
                                    continue;
                                }
                                // The event is lent for the call: a handler stops it or prevents its default.
                                const sol::object args[] = {sol::make_object(owner->lua, &event)};
                                call_callback(*owner, *handler.owner, handler.function, args, "a widget's handler");
                                *dispatched.heard = true;
                            }
                        });
        }));
    host.bus_subscriptions.push_back(host.events->subscribe<runtime::ui_widget_event>(
        [owner](const runtime::ui_widget_event& event)
        {
            const std::string name{runtime::ui_event_name(event.event.type)};
            each_widget(*owner,
                        [&](runtime::node&, script_host::state::widget_callbacks& entry)
                        {
                            if (entry.node != event.event.node)
                            {
                                return;
                            }
                            // A handler may add handlers: they run over the list as it is now.
                            const std::vector<script_host::state::widget_callbacks::handler> handlers = entry.handlers;
                            for (const auto& handler : handlers)
                            {
                                if (handler.event != name || handler.owner == nullptr)
                                {
                                    continue;
                                }
                                // A text field's events hand the handler its text in place of a value.
                                const bool text = event.event.type == runtime::ui_event_type::text_changed ||
                                                  event.event.type == runtime::ui_event_type::submit;
                                const sol::object args[] = {text ? sol::make_object(owner->lua, event.event.text)
                                                                 : sol::make_object(owner->lua, event.event.value),
                                                            sol::make_object(owner->lua, event.event.widget)};
                                call_callback(*owner, *handler.owner, handler.function, args, "a widget's handler");
                            }
                        });
        }));

    // What a screen reader says: an announcement, polite unless asked to be assertive.
    sol::table accessibility_table = host.lua.create_named_table("accessibility");
    accessibility_table.set_function(
        "announce",
        [owner](const std::string& text, sol::optional<std::string> politeness)
        {
            if (owner->services == nullptr || owner->services->accessibility == nullptr)
            {
                raise("accessibility.announce needs a running engine");
            }
            runtime::accessibility_politeness level = runtime::accessibility_politeness::polite;
            if (politeness && *politeness == "assertive")
            {
                level = runtime::accessibility_politeness::assertive;
            }
            else if (politeness && *politeness != "polite")
            {
                raise("accessibility.announce takes \"polite\" or \"assertive\", not '" + *politeness + "'");
            }
            owner->services->accessibility->announce(text, level);
        });
}
