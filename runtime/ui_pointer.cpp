// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <runtime/ui_pointer.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include <core/event.hpp>
#include <core/event_engine.hpp>
#include <core/input.hpp>
#include <platform/window.hpp>
#include <rendering_engine/render_world.hpp>
#include <rendering_engine/ui/label.hpp>
#include <rendering_engine/ui/layout_rect.hpp>
#include <rendering_engine/ui/panel.hpp>
#include <rendering_engine/ui/widgets.hpp>
#include <runtime/components/ui_document_component.hpp>
#include <runtime/components/ui_element_component.hpp>
#include <runtime/engine_services.hpp>
#include <runtime/node.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_manager.hpp>
#include <runtime/ui_events.hpp>
#include <runtime/ui_navigation.hpp>

namespace runtime
{
    namespace
    {
        namespace math = core::math;
        namespace ui = rendering_engine::ui;

        // The document and entry of the widget whose node @p handle names, while both live.
        std::pair<ui_document_state*, ui_document_state::widget_entry*> resolve(const node_handle& handle)
        {
            node* target = handle.get();
            ui_document_state* document = target != nullptr ? find_ui_document(*target) : nullptr;
            return {document, document != nullptr ? document->find(*target) : nullptr};
        }

        const ui::panel* panel_of(const node_handle& handle)
        {
            node* target = handle.get();
            const auto* component = target != nullptr ? target->get_component<ui_element_component>() : nullptr;
            return component != nullptr ? component->get_as<ui::panel>() : nullptr;
        }

        // The document of the widget whose node @p handle names and its index there, while both live.
        std::pair<ui_document_state*, std::size_t> locate(const node_handle& handle)
        {
            auto [document, entry] = resolve(handle);
            if (entry == nullptr)
            {
                return {nullptr, 0};
            }
            return {document, static_cast<std::size_t>(entry - document->widgets.data())};
        }

        // Dispatches @p event to the widget whose node @p target names, if it lives.
        void dispatch(const node_handle& target, ui_input& event)
        {
            if (auto [document, index] = locate(target); document != nullptr)
            {
                dispatch_ui_input(*document, index, event);
            }
        }

        ui_input input_of(ui_input_type type, const math::vec2& point, std::uint64_t pointer)
        {
            ui_input event;
            event.type = type;
            event.position = point;
            event.pointer = pointer;
            return event;
        }

        void set_state(const node_handle& handle, ui::state_flags state, bool on)
        {
            auto [document, entry] = resolve(handle);
            if (entry != nullptr)
            {
                document->set_state(*entry, state, on);
            }
        }
    } // namespace

    void ui_pointer::attach(const engine_services& services)
    {
        detach();
        m_services = &services;
        if (services.events == nullptr)
        {
            return;
        }
        // A finger is a pointer of its own; the mouse events the OS makes from one are left out.
        m_subscriptions.push_back(services.events->subscribe<core::mouse_move>(
            [this](const core::mouse_move& event)
            {
                math::vec2 drawable;
                const std::optional<math::vec2> point = to_pixels(event.m_x, event.m_y, drawable);
                if (point && !event.m_from_touch)
                {
                    move(*m_services->scenes, *point, drawable);
                }
            }));
        m_subscriptions.push_back(services.events->subscribe<core::mouse_key_down>(
            [this](const core::mouse_key_down& event)
            {
                math::vec2 drawable;
                const std::optional<math::vec2> point = to_pixels(event.m_x, event.m_y, drawable);
                if (point && !event.m_from_touch)
                {
                    press(*m_services->scenes, *point, drawable, event.m_key_code);
                }
            }));
        m_subscriptions.push_back(services.events->subscribe<core::finger_down>(
            [this](const core::finger_down& event)
            {
                math::vec2 drawable;
                if (const std::optional<math::vec2> point = to_pixels(event.m_x, event.m_y, drawable))
                {
                    press(*m_services->scenes, *point, drawable, core::mouse_key_code::left, event.m_finger + 1);
                }
            }));
        m_subscriptions.push_back(services.events->subscribe<core::finger_motion>(
            [this](const core::finger_motion& event)
            {
                math::vec2 drawable;
                if (const std::optional<math::vec2> point = to_pixels(event.m_x, event.m_y, drawable))
                {
                    move(*m_services->scenes, *point, drawable, event.m_finger + 1);
                }
            }));
        m_subscriptions.push_back(services.events->subscribe<core::finger_up>(
            [this](const core::finger_up& event)
            {
                math::vec2 drawable;
                if (const std::optional<math::vec2> point = to_pixels(event.m_x, event.m_y, drawable))
                {
                    release(*m_services->scenes, *point, drawable, core::mouse_key_code::left, event.m_finger + 1);
                }
            }));
        // A press the UI takes, and the keys typed into a text field, reach none of the game's input actions.
        if (services.input != nullptr)
        {
            services.input->set_pointer_claim(
                [this](core::mouse_key_code, const math::vec2& position)
                {
                    math::vec2 drawable;
                    const std::optional<math::vec2> point = to_pixels(position.x, position.y, drawable);
                    return point && claims(*m_services->scenes, *point, drawable);
                });
            services.input->set_key_claim([this](core::key_code) { return focused_text_field() != nullptr; });
            // The navigation actions, where the game has not bound its own: the arrows, Tab, Enter, Space and
            // Escape, the gamepad's d-pad, left stick, shoulders and face buttons.
            using binding = core::action_binding;
            const auto stick = [](core::gamepad_axis_code axis, core::axis_sign sign)
            { return binding::from_gamepad_axis(axis, sign); };
            const std::array<std::pair<const char*, std::vector<binding>>, navigation_action_count> defaults{{
                {"ui_up",
                 {binding::from_key(core::key_code::up),
                  binding::from_gamepad_button(core::gamepad_button_code::dpad_up),
                  stick(core::gamepad_axis_code::left_y, core::axis_sign::negative)}},
                {"ui_down",
                 {binding::from_key(core::key_code::down),
                  binding::from_gamepad_button(core::gamepad_button_code::dpad_down),
                  stick(core::gamepad_axis_code::left_y, core::axis_sign::positive)}},
                {"ui_left",
                 {binding::from_key(core::key_code::left),
                  binding::from_gamepad_button(core::gamepad_button_code::dpad_left),
                  stick(core::gamepad_axis_code::left_x, core::axis_sign::negative)}},
                {"ui_right",
                 {binding::from_key(core::key_code::right),
                  binding::from_gamepad_button(core::gamepad_button_code::dpad_right),
                  stick(core::gamepad_axis_code::left_x, core::axis_sign::positive)}},
                {"ui_next",
                 {binding::from_key(core::key_code::tab),
                  binding::from_gamepad_button(core::gamepad_button_code::right_shoulder)}},
                {"ui_previous", {binding::from_gamepad_button(core::gamepad_button_code::left_shoulder)}},
                {"ui_submit",
                 {binding::from_key(core::key_code::enter),
                  binding::from_key(core::key_code::keypad_enter),
                  binding::from_key(core::key_code::space),
                  binding::from_gamepad_button(core::gamepad_button_code::south)}},
                {"ui_cancel",
                 {binding::from_key(core::key_code::escape),
                  binding::from_gamepad_button(core::gamepad_button_code::east)}},
            }};
            for (const auto& [name, bindings] : defaults)
            {
                if (!services.input->has_action(name))
                {
                    services.input->bind_action(name, std::span<const binding>{bindings});
                }
            }
        }
        m_subscriptions.push_back(services.events->subscribe<core::mouse_wheel>(
            [this](const core::mouse_wheel& event)
            {
                math::vec2 drawable;
                if (const std::optional<math::vec2> point = to_pixels(event.m_x, event.m_y, drawable))
                {
                    wheel(*m_services->scenes, *point, drawable, event.m_delta_y);
                }
            }));
        m_subscriptions.push_back(services.events->subscribe<core::key_down>(
            [this](const core::key_down& event)
            {
                // Shortcuts follow the keyboard's layout, so Ctrl+Z undoes where the layout puts Z.
                key_down(event.m_layout_key_code != core::key_code::unknown ? event.m_layout_key_code
                                                                            : event.m_key_code);
            }));
        m_subscriptions.push_back(
            services.events->subscribe<core::key_up>([this](const core::key_up& event) { key_up(event.m_key_code); }));
        m_subscriptions.push_back(services.events->subscribe<core::text_input>([this](const core::text_input& event)
                                                                               { type(event.m_text); }));
        m_subscriptions.push_back(services.events->subscribe<core::text_editing>(
            [this](const core::text_editing& event) { compose(event.m_text, event.m_start); }));
        m_subscriptions.push_back(services.events->subscribe<core::mouse_key_up>(
            [this](const core::mouse_key_up& event)
            {
                math::vec2 drawable;
                const std::optional<math::vec2> point = to_pixels(event.m_x, event.m_y, drawable);
                if (point && !event.m_from_touch)
                {
                    release(*m_services->scenes, *point, drawable, event.m_key_code);
                }
            }));
    }

    void ui_pointer::detach()
    {
        focus(node_handle{});
        if (m_services != nullptr && m_services->input != nullptr)
        {
            m_services->input->set_pointer_claim({});
            m_services->input->set_key_claim({});
        }
        m_subscriptions.clear();
        m_services = nullptr;
    }

    std::optional<math::vec2> ui_pointer::to_pixels(float x, float y, math::vec2& drawable) const
    {
        if (m_services == nullptr || m_services->scenes == nullptr || m_services->window == nullptr ||
            !m_services->window->is_open())
        {
            return std::nullopt;
        }
        const platform::window_extent logical = m_services->window->size();
        const platform::window_extent pixels = m_services->window->pixel_size();
        drawable = math::vec2{static_cast<float>(pixels.width), static_cast<float>(pixels.height)};
        return ui::window_to_pixels(math::vec2{x, y},
                                    math::vec2{static_cast<float>(logical.width), static_cast<float>(logical.height)},
                                    drawable);
    }

    node_handle ui_pointer::topmost(scene_manager& scenes, const math::vec2& point, const math::vec2& drawable) const
    {
        return topmost_where(scenes,
                             point,
                             drawable,
                             [](const ui_document_state::widget_entry& entry)
                             { return ui::is_interactive(entry.kind) || ui::is_modal(entry.kind); });
    }

    node_handle
    ui_pointer::topmost_scrollable(scene_manager& scenes, const math::vec2& point, const math::vec2& drawable) const
    {
        // An open dialog over a view holds the pointer from it.
        const node_handle found = topmost_where(scenes,
                                                point,
                                                drawable,
                                                [](const ui_document_state::widget_entry& entry)
                                                { return ui::is_scrollable(entry.kind) || ui::is_modal(entry.kind); });
        auto [document, entry] = resolve(found);
        return entry != nullptr && ui::is_modal(entry->kind) ? node_handle{} : found;
    }

    template<typename Accepts>
    node_handle ui_pointer::topmost_where(scene_manager& scenes,
                                          const math::vec2& point,
                                          const math::vec2& drawable,
                                          Accepts accepts) const
    {
        const ui::rect area = ui::drawable_rect(drawable);
        node_handle found;
        std::size_t found_order = 0;
        std::size_t order = 0;
        for (std::size_t index = 0; index < scenes.scene_count(); ++index)
        {
            scene& target = scenes.scene_at(index);
            target.each<ui_document_component>(
                [&](node& holder, ui_document_component& component)
                {
                    for (const std::shared_ptr<ui_document_state>& document : component.documents)
                    {
                        // A document on another surface than the one the pointer is on passes it by.
                        if (document->closed || !takes_document(holder, *document))
                        {
                            order += document->widgets.size();
                            continue;
                        }
                        for (const ui_document_state::widget_entry& entry : document->widgets)
                        {
                            ++order;
                            node* widget = entry.node.get();
                            if (!accepts(entry) || (entry.states & ui::widget_state::disabled) != 0 ||
                                widget == nullptr || !widget->is_effective_active())
                            {
                                continue;
                            }
                            const auto* element = widget->get_component<ui_element_component>();
                            const auto* panel = element != nullptr ? element->get_as<ui::panel>() : nullptr;
                            if (panel == nullptr || !panel->is_visible() || !panel->contains(area, point))
                            {
                                continue;
                            }
                            // The proxies' order is the order they paint in; without a world, the walk's.
                            const std::size_t painted = target.world() != nullptr
                                                            ? target.world()->ui_element_position(element->proxy())
                                                            : order;
                            const std::size_t rank = painted == static_cast<std::size_t>(-1) ? order : painted;
                            if (found.get() == nullptr || rank >= found_order)
                            {
                                found = entry.node;
                                found_order = rank;
                            }
                        }
                    }
                });
        }
        return found;
    }

    void ui_pointer::drag(const node_handle& slider, const math::vec2& point, const math::vec2& drawable)
    {
        auto [document, entry] = resolve(slider);
        if (entry == nullptr || entry->kind != ui::widget_kind::slider)
        {
            return;
        }
        ui_document_state::widget_entry* track = document->find(ui::part_name(entry->name, "track"));
        const ui::panel* panel = track != nullptr ? panel_of(track->node) : panel_of(slider);
        const ui::widget* source = ui::find_widget(document->doc, entry->name);
        if (panel == nullptr || source == nullptr)
        {
            return;
        }
        const ui::rect span = panel->get_rect().resolve(ui::drawable_rect(drawable));
        const float width = span.size().x;
        const float fraction = width > 0.0f ? (point.x - span.min.x) / width : 0.0f;
        const ui::value_range range = ui::range_of(*source);
        document->set_value(*entry, range.min + fraction * (range.max - range.min));
    }

    void ui_pointer::hide_tooltip()
    {
        if (auto [document, entry] = resolve(m_tooltip_owner); entry != nullptr && m_tooltip_shown)
        {
            document->show_tooltip(*entry, false);
        }
        m_tooltip_shown = false;
        m_tooltip_time = 0.0f;
    }

    template<typename Visit>
    void ui_pointer::each_document(scene_manager& scenes, Visit visit, bool all) const
    {
        for (std::size_t index = 0; index < scenes.scene_count(); ++index)
        {
            scenes.scene_at(index).each<ui_document_component>(
                [this, &visit, all](node& holder, ui_document_component& component)
                {
                    for (const std::shared_ptr<ui_document_state>& document : component.documents)
                    {
                        if (all || (!document->closed && takes_document(holder, *document)))
                        {
                            visit(*document);
                        }
                    }
                });
        }
    }

    void ui_pointer::set_document_filter(std::function<bool(const ui_document_state&)> accepts)
    {
        m_document_filter = std::move(accepts);
    }

    void ui_pointer::move_at(scene_manager& scenes,
                             const math::vec2& point,
                             const math::vec2& drawable,
                             std::uint64_t pointer)
    {
        // The widget under the pointer hears it come and go, and move; a press's captured widget hears the drag.
        const node_handle over = topmost_where(
            scenes, point, drawable, [](const ui_document_state::widget_entry& entry) { return !entry.name.empty(); });
        if (over != m_over)
        {
            ui_input leave = input_of(ui_input_type::pointer_leave, point, pointer);
            dispatch(m_over, leave);
            ui_input enter = input_of(ui_input_type::pointer_enter, point, pointer);
            dispatch(over, enter);
            m_over = over;
        }
        ui_input moved = input_of(ui_input_type::pointer_move, point, pointer);
        moved.delta = point - m_last_point;
        dispatch(m_captured.get() != nullptr ? m_captured : over, moved);
        if (m_down && m_captured.get() != nullptr && point != m_last_point)
        {
            ui_input dragged = input_of(ui_input_type::drag, point, pointer);
            dragged.delta = point - m_last_point;
            dispatch(m_captured, dragged);
        }
        m_last_point = point;

        // The tooltip of the topmost widget under the pointer that has one shows once the pointer rests there.
        const node_handle owner = topmost_where(scenes,
                                                point,
                                                drawable,
                                                [](const ui_document_state::widget_entry& entry)
                                                { return entry.has_tooltip || ui::is_modal(entry.kind); });
        if (owner != m_tooltip_owner)
        {
            hide_tooltip();
            m_tooltip_owner = owner;
        }
        const node_handle under = topmost(scenes, point, drawable);
        if (under != m_hovered)
        {
            set_state(m_hovered, ui::widget_state::hover, false);
            set_state(under, ui::widget_state::hover, true);
            m_hovered = under;
        }
        if (m_pressed.get() != nullptr && !m_press_prevented)
        {
            drag(m_pressed, point, drawable);
        }
        if (auto [document, entry] = resolve(m_focused); entry != nullptr && m_selecting)
        {
            document->place_caret_at(*entry, point.x, true);
            place_text_input();
        }
        if (auto [document, entry] = resolve(m_dragged); entry != nullptr)
        {
            const float scale = document->context.scale > 0.0f ? document->context.scale : 1.0f;
            const float delta = (m_drag_y - point.y) / scale;
            m_drag_y = point.y;
            m_drag_motion += delta;
            document->scroll_by(*entry, delta);
        }
    }

    void ui_pointer::wheel(scene_manager& scenes,
                           const math::vec2& screen_point,
                           const math::vec2& screen_drawable,
                           float delta)
    {
        forget_gone_surfaces();
        const located at = locate_point(scenes, screen_point, screen_drawable);
        const surface_scope scope{*this, at.surface};
        const math::vec2& point = at.point;
        const math::vec2& drawable = at.drawable;
        ui_input turned = input_of(ui_input_type::wheel, point, 0);
        turned.delta = math::vec2{0.0f, delta};
        dispatch(topmost_where(scenes,
                               point,
                               drawable,
                               [](const ui_document_state::widget_entry& entry) { return !entry.name.empty(); }),
                 turned);
        if (turned.default_prevented())
        {
            return;
        }
        const node_handle view = topmost_scrollable(scenes, point, drawable);
        if (auto [document, entry] = resolve(view); entry != nullptr)
        {
            entry->scroll.velocity = 0.0f;
            document->scroll_by(*entry, -delta * wheel_step);
        }
    }

    void ui_pointer::press_at(scene_manager& scenes,
                              const math::vec2& point,
                              const math::vec2& drawable,
                              core::mouse_key_code button,
                              std::uint64_t pointer)
    {
        move_at(scenes, point, drawable, pointer);
        // The widget under the pointer hears the press first; it, or a listener's choice, keeps the pointer until
        // the press ends.
        ui_input down = input_of(ui_input_type::pointer_down, point, pointer);
        down.button = button;
        dispatch(m_over, down);
        m_captured = down.captured().get() != nullptr ? down.captured() : m_over;
        m_down = true;
        m_press_button = button;
        m_press_pointer = pointer;
        m_press_ended = false;
        m_press_prevented = down.default_prevented();
        if (button != core::mouse_key_code::left || m_press_prevented)
        {
            return;
        }
        m_pressed = m_hovered;
        hide_tooltip();
        // A press anywhere but on an open dropdown or its options closes it.
        node_handle keep;
        if (auto [document, entry] = resolve(m_pressed); entry != nullptr)
        {
            keep = entry->node;
            if (const std::size_t at = entry->name.rfind("/option_"); at != std::string::npos)
            {
                if (const ui_document_state::widget_entry* owner = document->find(entry->name.substr(0, at)))
                {
                    keep = owner->node;
                }
            }
        }
        // Every surface's open dropdowns close, the screen's and the world panels'.
        each_document(scenes, [&keep](ui_document_state& document) { document.close_dropdowns(keep); }, true);
        // A press on a text field gives it the keyboard and places its caret; anywhere else takes the keyboard.
        auto [pressed_document, pressed_entry] = resolve(m_pressed);
        if (pressed_entry != nullptr && pressed_entry->edit != nullptr)
        {
            focus(m_pressed);
            pressed_document->place_caret_at(*pressed_entry, point.x, m_shift);
            m_selecting = true;
            place_text_input();
        }
        else
        {
            focus(node_handle{});
        }
        if (m_pressed.get() == nullptr)
        {
            // Where no widget takes the press, a scroll or list view under it is dragged.
            m_dragged = topmost_scrollable(scenes, point, drawable);
            m_drag_y = point.y;
            m_drag_motion = 0.0f;
            m_drag_speed = 0.0f;
            if (auto [document, entry] = resolve(m_dragged); entry != nullptr)
            {
                entry->scroll.velocity = 0.0f;
            }
            return;
        }
        set_state(m_pressed, ui::widget_state::pressed, true);
        drag(m_pressed, point, drawable);
    }

    void ui_pointer::release_at(scene_manager& scenes,
                                const math::vec2& point,
                                const math::vec2& drawable,
                                core::mouse_key_code button,
                                std::uint64_t pointer)
    {
        move_at(scenes, point, drawable, pointer);
        ui_input up = input_of(ui_input_type::pointer_up, point, pointer);
        up.button = button;
        // A press that ended as its surface went heard its end then; its release goes to no widget.
        if (m_press_ended)
        {
            m_press_ended = false;
        }
        else
        {
            dispatch(m_captured.get() != nullptr ? m_captured : m_over, up);
        }
        m_captured = node_handle{};
        m_down = false;
        if (button != core::mouse_key_code::left)
        {
            return;
        }
        const bool prevented = m_press_prevented || up.default_prevented();
        m_press_prevented = false;
        m_selecting = false;
        if (auto [document, entry] = resolve(m_dragged); entry != nullptr)
        {
            // Let go, the content keeps the speed it was dragged at.
            entry->scroll.velocity = m_drag_speed;
        }
        m_dragged = node_handle{};
        const node_handle pressed = m_pressed;
        m_pressed = node_handle{};
        if (pressed.get() == nullptr)
        {
            return;
        }
        set_state(pressed, ui::widget_state::pressed, false);
        if (pressed == m_hovered && !prevented)
        {
            auto [document, entry] = resolve(pressed);
            if (entry != nullptr)
            {
                document->click(*entry);
            }
        }
    }

    void ui_pointer::focus(const node_handle& field)
    {
        auto [document, entry] = resolve(field);
        const node_handle wanted = entry != nullptr && is_focusable(*entry) ? field : node_handle{};
        if (wanted == m_focused)
        {
            return;
        }
        const node_handle previous = m_focused;
        if (auto [old_document, old_entry] = resolve(previous); old_entry != nullptr)
        {
            // A text field shows its caret while it has the focus; any widget is :focus.
            old_document->set_focused(*old_entry, false);
            old_document->set_state(*old_entry, ui::widget_state::focus, false);
        }
        m_focused = wanted;
        m_selecting = false;
        if (entry != nullptr && wanted.get() != nullptr)
        {
            document->set_focused(*entry, true);
            document->set_state(*entry, ui::widget_state::focus, true);
        }
        ui_input blur = input_of(ui_input_type::blur, m_last_point, 0);
        dispatch(previous, blur);
        ui_input focused = input_of(ui_input_type::focus, m_last_point, 0);
        dispatch(m_focused, focused);
        if (m_services != nullptr && m_services->window != nullptr && m_services->window->is_open())
        {
            m_services->window->set_text_input(focused_text_field() != nullptr);
        }
        place_text_input();
    }

    void ui_pointer::place_text_input()
    {
        auto [document, entry] = resolve(m_focused);
        // A world panel's field has no place on the screen to put the input method's candidates beside.
        if (entry == nullptr || document->canvas || m_services == nullptr || m_services->window == nullptr ||
            !m_services->window->is_open())
        {
            return;
        }
        // The field's rect in drawable pixels, in the window's points.
        const platform::window_extent logical = m_services->window->size();
        const platform::window_extent pixels = m_services->window->pixel_size();
        const math::vec2 drawable{static_cast<float>(pixels.width), static_cast<float>(pixels.height)};
        const float to_points =
            pixels.width > 0 ? static_cast<float>(logical.width) / static_cast<float>(pixels.width) : 1.0f;
        const ui::rect area = entry->rect.resolve(ui::drawable_rect(drawable));
        m_services->window->set_text_input_area(area.min.x * to_points,
                                                area.min.y * to_points,
                                                area.size().x * to_points,
                                                area.size().y * to_points,
                                                entry->caret_x * to_points);
    }

    void ui_pointer::key_down(core::key_code key)
    {
        switch (key)
        {
        case core::key_code::left_shift:
        case core::key_code::right_shift:
            m_shift = true;
            return;
        case core::key_code::left_ctrl:
        case core::key_code::right_ctrl:
        case core::key_code::left_gui:
        case core::key_code::right_gui:
            m_command = true;
            return;
        default:
            break;
        }
        if (m_focused.get() == nullptr)
        {
            return;
        }
        if (focused_text_field() == nullptr)
        {
            // Any other focused widget hears the key; the navigation actions move and press it (update).
            ui_input pressed = input_of(ui_input_type::key_down, m_last_point, 0);
            pressed.key = key;
            dispatch(m_focused, pressed);
            return;
        }
        // The focused text field hears the key, and Enter as a submit and Escape as a cancel, before it reacts.
        ui_input pressed = input_of(ui_input_type::key_down, m_last_point, 0);
        pressed.key = key;
        dispatch(m_focused, pressed);
        bool prevented = pressed.default_prevented();
        if (key == core::key_code::enter || key == core::key_code::keypad_enter || key == core::key_code::escape)
        {
            ui_input action = input_of(
                key == core::key_code::escape ? ui_input_type::cancel : ui_input_type::submit, m_last_point, 0);
            dispatch(m_focused, action);
            prevented = prevented || action.default_prevented();
        }
        if (prevented)
        {
            return;
        }
        if (key == core::key_code::escape)
        {
            focus(node_handle{});
            return;
        }
        if (auto [document, entry] = resolve(m_focused); entry != nullptr)
        {
            document->edit_key(*entry, key, m_command, m_shift);
            place_text_input();
        }
    }

    void ui_pointer::key_up(core::key_code key)
    {
        switch (key)
        {
        case core::key_code::left_shift:
        case core::key_code::right_shift:
            m_shift = false;
            break;
        case core::key_code::left_ctrl:
        case core::key_code::right_ctrl:
        case core::key_code::left_gui:
        case core::key_code::right_gui:
            m_command = false;
            break;
        default:
            break;
        }
        ui_input released = input_of(ui_input_type::key_up, m_last_point, 0);
        released.key = key;
        dispatch(m_focused, released);
    }

    void ui_pointer::type(std::string_view text)
    {
        if (focused_text_field() == nullptr || m_command)
        {
            return;
        }
        ui_input typed = input_of(ui_input_type::text, m_last_point, 0);
        typed.text = std::string{text};
        dispatch(m_focused, typed);
        if (auto [document, entry] = resolve(m_focused); entry != nullptr && !typed.default_prevented())
        {
            document->type_text(*entry, text);
            place_text_input();
        }
    }

    void ui_pointer::compose(std::string_view text, int cursor)
    {
        if (auto [document, entry] = resolve(m_focused); entry != nullptr)
        {
            document->compose_text(*entry, text, cursor);
        }
    }

    bool
    ui_pointer::claims(scene_manager& scenes, const math::vec2& screen_point, const math::vec2& screen_drawable) const
    {
        const located at = locate_point(scenes, screen_point, screen_drawable);
        if (!at.on_surface)
        {
            return false;
        }
        const surface_scope scope{*this, at.surface};
        return takes_press(scenes, at.point, at.drawable);
    }

    bool ui_pointer::takes_press(scene_manager& scenes, const math::vec2& point, const math::vec2& drawable) const
    {
        const node_handle over = topmost_where(
            scenes, point, drawable, [](const ui_document_state::widget_entry& entry) { return !entry.name.empty(); });
        auto [document, index] = locate(over);
        // The widget or an ancestor takes the pointer: a control, a scrolling view, a dialog, or a listener of presses.
        for (; document != nullptr && index < document->widgets.size(); index = document->widgets[index].parent)
        {
            const ui_document_state::widget_entry& entry = document->widgets[index];
            if (ui::is_interactive(entry.kind) || ui::is_modal(entry.kind) || ui::is_scrollable(entry.kind) ||
                std::any_of(entry.listeners.begin(),
                            entry.listeners.end(),
                            [](const ui_input_listener& listener)
                            { return listener.type == ui_input_type::pointer_down; }))
            {
                return true;
            }
        }
        return false;
    }

    void ui_pointer::update(scene_manager& scenes, float seconds)
    {
        forget_gone_surfaces();
        // A focused field disabled, hidden or destroyed gives the keyboard back.
        if (auto [document, entry] = resolve(m_focused);
            m_focused.get() != nullptr && (entry == nullptr || (entry->states & ui::widget_state::disabled) != 0 ||
                                           !m_focused.get()->is_effective_active()))
        {
            focus(node_handle{});
        }
        if (seconds > 0.0f)
        {
            // The drag's speed, eased over a few frames so one still frame before the release does not stop it dead.
            m_drag_speed = 0.5f * m_drag_speed + 0.5f * (m_drag_motion / seconds);
            m_drag_motion = 0.0f;
        }
        if (auto [document, entry] = resolve(m_tooltip_owner); entry != nullptr && !m_tooltip_shown)
        {
            m_tooltip_time += seconds;
            if (m_tooltip_time >= tooltip_delay && entry->has_tooltip)
            {
                document->show_tooltip(*entry, true);
                m_tooltip_shown = true;
            }
        }
        // Every document keeps moving, a screen's or not.
        each_document(
            scenes, [this, seconds](ui_document_state& document) { document.tick(seconds, m_dragged); }, true);
        poll_navigation(scenes, seconds);
        // A prompt shows the control of the device the player used last: a change of device or of a binding lays
        // the rich labels holding one out again.
        if (m_services != nullptr && m_services->input != nullptr &&
            m_services->input->prompt_revision() != m_prompt_revision)
        {
            m_prompt_revision = m_services->input->prompt_revision();
            refresh_prompts(scenes);
        }
    }

    void ui_pointer::refresh_prompts(scene_manager& scenes) const
    {
        each_document(
            scenes,
            [](ui_document_state& document)
            {
                for (const ui_document_state::widget_entry& entry : document.widgets)
                {
                    node* target = entry.node.get();
                    auto* component = target != nullptr ? target->get_component<ui_element_component>() : nullptr;
                    if (auto* label = component != nullptr ? component->get_as<ui::label>() : nullptr)
                    {
                        label->refresh_prompts();
                    }
                }
            },
            true);
    }

    void ui_pointer::poll_navigation(scene_manager& scenes, float seconds)
    {
        if (m_services == nullptr || m_services->input == nullptr)
        {
            return;
        }
        static constexpr std::array<const char*, navigation_action_count> names{
            "ui_up", "ui_down", "ui_left", "ui_right", "ui_next", "ui_previous", "ui_submit", "ui_cancel"};
        for (std::size_t action = 0; action < names.size(); ++action)
        {
            const bool down = m_services->input->is_action_down(names[action]);
            const bool pressed = down && !m_navigation_down[action];
            m_navigation_down[action] = down;
            // A direction held repeats after a delay.
            bool repeat = false;
            if (down && action < 4)
            {
                m_navigation_held[action] = pressed ? 0.0f : m_navigation_held[action] + seconds;
                if (m_navigation_held[action] >= navigation_repeat_delay)
                {
                    m_navigation_held[action] -= navigation_repeat_interval;
                    repeat = true;
                }
            }
            if (!pressed && !repeat)
            {
                continue;
            }
            // A text field keeps the keys it edits with: only the tab order moves the focus out of it.
            if (focused_text_field() != nullptr && action != 4 && action != 5)
            {
                continue;
            }
            switch (action)
            {
            case 0:
                navigate(scenes, math::vec2{0.0f, -1.0f});
                break;
            case 1:
                navigate(scenes, math::vec2{0.0f, 1.0f});
                break;
            case 2:
                navigate(scenes, math::vec2{-1.0f, 0.0f});
                break;
            case 3:
                navigate(scenes, math::vec2{1.0f, 0.0f});
                break;
            case 4:
                focus_next(scenes, !m_shift);
                break;
            case 5:
                focus_next(scenes, false);
                break;
            case 6:
                submit();
                break;
            default:
                cancel(scenes);
                break;
            }
        }
    }

    bool ui_pointer::is_focusable(const ui_document_state::widget_entry& entry)
    {
        node* target = entry.node.get();
        const auto* component = target != nullptr ? target->get_component<ui_element_component>() : nullptr;
        const ui::element* element = component != nullptr ? component->get() : nullptr;
        return target != nullptr && ui::is_interactive(entry.kind) &&
               (entry.states & ui::widget_state::disabled) == 0 && target->is_effective_active() &&
               element != nullptr && element->is_visible();
    }

    std::vector<ui_pointer::focus_candidate> ui_pointer::focusables(scene_manager& scenes) const
    {
        std::vector<focus_candidate> out;
        each_document(scenes,
                      [&out](ui_document_state& document)
                      {
                          const ui::rect area = ui::drawable_rect(document.context.drawable);
                          for (std::size_t index = 0; index < document.widgets.size(); ++index)
                          {
                              const ui_document_state::widget_entry& entry = document.widgets[index];
                              if (is_focusable(entry))
                              {
                                  out.push_back(
                                      focus_candidate{entry.node, &document, index, entry.rect.resolve(area)});
                              }
                          }
                      });
        return out;
    }

    ui_document_state::widget_entry* ui_pointer::focused_text_field() const
    {
        auto [document, entry] = resolve(m_focused);
        return entry != nullptr && entry->edit != nullptr ? entry : nullptr;
    }

    bool ui_pointer::navigate(scene_manager& scenes, const math::vec2& direction)
    {
        forget_gone_surfaces();
        const surface_scope scope{*this, navigation_surface()};
        const std::vector<focus_candidate> candidates = focusables(scenes);
        const auto current =
            std::find_if(candidates.begin(),
                         candidates.end(),
                         [this](const focus_candidate& candidate) { return candidate.node == m_focused; });
        if (current == candidates.end())
        {
            // With nothing focused, a move focuses the first widget that takes the focus.
            if (candidates.empty())
            {
                return false;
            }
            focus(candidates.front().node);
            return true;
        }
        ui_input moved = input_of(ui_input_type::navigate, m_last_point, 0);
        moved.direction = direction;
        dispatch(m_focused, moved);
        if (moved.default_prevented())
        {
            return true;
        }
        ui_document_state& document = *current->document;
        ui_document_state::widget_entry& entry = document.widgets[current->index];
        const bool horizontal = std::abs(direction.x) >= std::abs(direction.y);
        // A slider steps its value left and right.
        if (entry.kind == ui::widget_kind::slider && horizontal)
        {
            if (const ui::widget* source = ui::find_widget(document.doc, entry.name))
            {
                const ui::value_range range = ui::range_of(*source);
                const float step = range.step > 0.0f ? range.step : (range.max - range.min) / 10.0f;
                document.set_value(entry, document.value(entry) + (direction.x < 0.0f ? -step : step));
            }
            return true;
        }
        // A style's override names where the focus goes, else the nearest widget that way.
        const std::string& named = horizontal ? (direction.x < 0.0f ? entry.style.nav_left : entry.style.nav_right)
                                              : (direction.y < 0.0f ? entry.style.nav_up : entry.style.nav_down);
        if (!named.empty())
        {
            if (const ui_document_state::widget_entry* target = document.find(named);
                target != nullptr && is_focusable(*target))
            {
                focus(target->node);
                return true;
            }
        }
        std::vector<ui::rect> rects;
        rects.reserve(candidates.size());
        for (const focus_candidate& candidate : candidates)
        {
            rects.push_back(candidate.rect);
        }
        const std::optional<std::size_t> next =
            navigate_rects(rects, static_cast<std::size_t>(current - candidates.begin()), direction);
        if (!next)
        {
            return false;
        }
        focus(candidates[*next].node);
        return true;
    }

    bool ui_pointer::focus_next(scene_manager& scenes, bool forward)
    {
        forget_gone_surfaces();
        const surface_scope scope{*this, navigation_surface()};
        const std::vector<focus_candidate> candidates = focusables(scenes);
        if (candidates.empty())
        {
            return false;
        }
        const auto current =
            std::find_if(candidates.begin(),
                         candidates.end(),
                         [this](const focus_candidate& candidate) { return candidate.node == m_focused; });
        std::size_t index = 0;
        if (current != candidates.end())
        {
            const std::size_t at = static_cast<std::size_t>(current - candidates.begin());
            index = forward ? (at + 1) % candidates.size() : (at + candidates.size() - 1) % candidates.size();
        }
        else if (!forward)
        {
            index = candidates.size() - 1;
        }
        focus(candidates[index].node);
        return true;
    }

    bool ui_pointer::submit()
    {
        auto [document, entry] = resolve(m_focused);
        if (entry == nullptr)
        {
            return false;
        }
        ui_input pressed = input_of(ui_input_type::submit, m_last_point, 0);
        dispatch(m_focused, pressed);
        if (pressed.default_prevented())
        {
            return true;
        }
        // A text field submits its text; any other widget is clicked.
        if (entry->edit != nullptr)
        {
            document->emit(*entry, ui_event_type::submit);
        }
        else
        {
            document->click(*entry);
        }
        return true;
    }

    bool ui_pointer::cancel(scene_manager& scenes)
    {
        forget_gone_surfaces();
        const surface_scope scope{*this, navigation_surface()};
        ui_input backed = input_of(ui_input_type::cancel, m_last_point, 0);
        dispatch(m_focused, backed);
        if (backed.default_prevented())
        {
            return true;
        }
        // Backing out closes an open dropdown first, and gives up the focus after.
        bool closed = false;
        each_document(scenes,
                      [&closed](ui_document_state& document)
                      {
                          for (ui_document_state::widget_entry& entry : document.widgets)
                          {
                              closed = closed || entry.open;
                          }
                          document.close_dropdowns();
                      });
        if (closed)
        {
            // The focus goes back to the dropdown an option of which had it.
            if (auto [document, entry] = resolve(m_focused); entry != nullptr)
            {
                if (const std::size_t at = entry->name.rfind("/option_"); at != std::string::npos)
                {
                    if (const ui_document_state::widget_entry* owner = document->find(entry->name.substr(0, at)))
                    {
                        focus(owner->node);
                    }
                }
            }
            return true;
        }
        const bool had = m_focused.get() != nullptr;
        focus(node_handle{});
        // Backing out of an active world panel with nothing focused on it leaves it; one a modal screen holds keeps its
        // activation for when the screen goes.
        if (!had && m_navigation_surface.get() != nullptr && m_surface == m_navigation_surface)
        {
            m_navigation_surface = node_handle{};
            return true;
        }
        return had;
    }

    ui_pointer::surface_scope::surface_scope(const ui_pointer& in_owner, const node_handle& surface)
        : owner{in_owner}, saved{in_owner.m_surface}
    {
        owner.m_surface = surface;
    }

    ui_pointer::surface_scope::~surface_scope()
    {
        owner.m_surface = saved;
    }

    bool ui_pointer::takes_document(const node& holder, const ui_document_state& document) const
    {
        // A world panel's documents take the pointer on that panel alone, the screen's on the screen alone.
        if (document.canvas)
        {
            // A modal screen holds the world's panels as it holds the screen's documents under it.
            return m_surface.get() == &holder && (!m_document_filter || m_document_filter(document));
        }
        // A hidden anchored document takes nothing.
        if (document.anchor && !document.anchor->shown)
        {
            return false;
        }
        return m_surface == node_handle{} && (!m_document_filter || m_document_filter(document));
    }

    std::optional<math::dray>
    ui_pointer::world_ray(scene_manager& scenes, const math::vec2& point, const math::vec2& drawable) const
    {
        if (m_world_pointer == ui_world_pointer_mode::off || scenes.scene_count() == 0)
        {
            return std::nullopt;
        }
        const rendering_engine::render_world* world = scenes.scene_at(0).world();
        if (world == nullptr)
        {
            return std::nullopt;
        }
        const math::vec2 through = m_world_pointer == ui_world_pointer_mode::crosshair
                                       ? math::vec2{drawable.x * 0.5f, drawable.y * 0.5f}
                                       : point;
        return screen_ray(*world, through, drawable);
    }

    bool ui_pointer::panel_takes_pointer(const node_handle& root) const
    {
        node* widgets = root.get();
        const auto* component = widgets != nullptr ? widgets->get_component<ui_document_component>() : nullptr;
        if (component == nullptr)
        {
            return false;
        }
        const surface_scope scope{*this, root};
        return std::any_of(component->documents.begin(),
                           component->documents.end(),
                           [this, widgets](const std::shared_ptr<ui_document_state>& document)
                           { return !document->closed && takes_document(*widgets, *document); });
    }

    ui_pointer::located ui_pointer::held(const std::optional<math::dray>& ray) const
    {
        // A press on the screen stays on the screen; one on a world panel follows the ray on the panel's plane.
        if (m_capture_surface.get() != nullptr && ray)
        {
            if (const std::optional<ui_world_target> on = project_onto_panel(m_capture_surface, *ray))
            {
                return located{m_capture_surface, on->point, on->drawable};
            }
        }
        return located{m_capture_surface, m_last_point, m_capture_drawable};
    }

    ui_pointer::located
    ui_pointer::locate_point(scene_manager& scenes, const math::vec2& point, const math::vec2& drawable) const
    {
        const located screen{node_handle{}, point, drawable};
        if (m_held)
        {
            if (m_capture_surface.get() == nullptr)
            {
                return screen;
            }
            return held(world_ray(scenes, point, drawable));
        }
        // A widget of the screen's that takes the press there wins over the world behind it.
        {
            const surface_scope scope{*this, node_handle{}};
            if (takes_press(scenes, point, drawable))
            {
                return screen;
            }
        }
        if (const std::optional<math::dray> ray = world_ray(scenes, point, drawable))
        {
            if (const std::optional<ui_world_target> hit = pick_world_panel(scenes, *ray);
                hit && panel_takes_pointer(hit->root))
            {
                return located{hit->root, hit->point, hit->drawable};
            }
        }
        return screen;
    }

    ui_pointer::located ui_pointer::locate_ray(scene_manager& scenes, const math::dray& ray) const
    {
        if (m_held)
        {
            return held(ray);
        }
        if (const std::optional<ui_world_target> hit = pick_world_panel(scenes, ray);
            hit && panel_takes_pointer(hit->root))
        {
            return located{hit->root, hit->point, hit->drawable};
        }
        // Off every panel: on no surface, so the pointer leaves what it was over and presses nothing.
        located nowhere{node_handle{}, math::vec2{-1.0f, -1.0f}, math::vec2{1.0f, 1.0f}};
        nowhere.on_surface = false;
        return nowhere;
    }

    void ui_pointer::enter(const located& at)
    {
        if (!m_pointer_surface_known || at.surface != m_pointer_surface)
        {
            // Points of two surfaces are no distance apart.
            m_last_point = at.point;
            m_pointer_surface = at.surface;
            m_pointer_surface_known = true;
        }
    }

    void ui_pointer::hold(const located& at)
    {
        m_held = true;
        m_capture_surface = at.surface;
        m_capture_drawable = at.drawable;
    }

    void ui_pointer::let_go()
    {
        m_held = false;
        m_capture_surface = node_handle{};
    }

    void ui_pointer::forget_gone_surfaces()
    {
        // A panel destroyed, rebuilt or hidden holds neither the navigation nor the pointer.
        const auto gone = [](const node_handle& surface)
        { return surface != node_handle{} && (surface.get() == nullptr || !surface.get()->is_effective_active()); };
        if (gone(m_navigation_surface))
        {
            m_navigation_surface = node_handle{};
        }
        if (gone(m_pointer_surface))
        {
            m_pointer_surface = node_handle{};
            m_pointer_surface_known = false;
        }
        if (gone(m_capture_surface))
        {
            // The press on it ends there: its widgets hear no more of the pointer, their release clicks nothing, and
            // the widget it captured hears its end once the press is over, so a listener that calls back in finds no
            // press to end.
            const bool was_down = m_down;
            const node_handle captured = m_captured;
            ui_input up = input_of(ui_input_type::pointer_up, m_last_point, m_press_pointer);
            up.button = m_press_button;
            set_state(m_pressed, ui::widget_state::pressed, false);
            m_pressed = node_handle{};
            m_captured = node_handle{};
            m_dragged = node_handle{};
            m_down = false;
            m_press_prevented = false;
            m_selecting = false;
            m_press_ended = was_down;
            let_go();
            if (was_down)
            {
                dispatch(captured, up);
            }
        }
    }

    node_handle ui_pointer::navigation_surface() const
    {
        // An active panel a modal screen holds leaves the navigation to the screen's documents until it goes.
        return m_navigation_surface.get() != nullptr && panel_takes_pointer(m_navigation_surface) ? m_navigation_surface
                                                                                                  : node_handle{};
    }

    void
    ui_pointer::move(scene_manager& scenes, const math::vec2& point, const math::vec2& drawable, std::uint64_t pointer)
    {
        forget_gone_surfaces();
        const located at = locate_point(scenes, point, drawable);
        enter(at);
        const surface_scope scope{*this, at.surface};
        move_at(scenes, at.point, at.drawable, pointer);
    }

    void ui_pointer::press(scene_manager& scenes,
                           const math::vec2& point,
                           const math::vec2& drawable,
                           core::mouse_key_code button,
                           std::uint64_t pointer)
    {
        forget_gone_surfaces();
        const located at = locate_point(scenes, point, drawable);
        enter(at);
        const surface_scope scope{*this, at.surface};
        press_at(scenes, at.point, at.drawable, button, pointer);
        hold(at);
    }

    void ui_pointer::release(scene_manager& scenes,
                             const math::vec2& point,
                             const math::vec2& drawable,
                             core::mouse_key_code button,
                             std::uint64_t pointer)
    {
        forget_gone_surfaces();
        const located at = locate_point(scenes, point, drawable);
        enter(at);
        const surface_scope scope{*this, at.surface};
        release_at(scenes, at.point, at.drawable, button, pointer);
        let_go();
    }

    void ui_pointer::move_ray(scene_manager& scenes, const math::dray& ray, std::uint64_t pointer)
    {
        forget_gone_surfaces();
        const located at = locate_ray(scenes, ray);
        enter(at);
        const surface_scope scope{*this, at.surface};
        move_at(scenes, at.point, at.drawable, pointer);
    }

    void ui_pointer::press_ray(scene_manager& scenes,
                               const math::dray& ray,
                               core::mouse_key_code button,
                               std::uint64_t pointer)
    {
        forget_gone_surfaces();
        const located at = locate_ray(scenes, ray);
        enter(at);
        const surface_scope scope{*this, at.surface};
        if (!at.on_surface)
        {
            // A ray that meets no panel presses nothing: it only leaves what the pointer was over.
            move_at(scenes, at.point, at.drawable, pointer);
            return;
        }
        press_at(scenes, at.point, at.drawable, button, pointer);
        hold(at);
    }

    void ui_pointer::release_ray(scene_manager& scenes,
                                 const math::dray& ray,
                                 core::mouse_key_code button,
                                 std::uint64_t pointer)
    {
        forget_gone_surfaces();
        const located at = locate_ray(scenes, ray);
        enter(at);
        const surface_scope scope{*this, at.surface};
        if (!at.on_surface)
        {
            move_at(scenes, at.point, at.drawable, pointer);
            return;
        }
        release_at(scenes, at.point, at.drawable, button, pointer);
        let_go();
    }

    bool ui_pointer::activate_panel(scene_manager& scenes, const node_handle& root)
    {
        forget_gone_surfaces();
        // A panel destroyed or hidden is not activated.
        if (root != node_handle{} && (root.get() == nullptr || !root.get()->is_effective_active()))
        {
            return false;
        }
        if (root == m_navigation_surface)
        {
            return true;
        }
        const node_handle before = navigation_surface();
        m_navigation_surface = root;
        const node_handle after = navigation_surface();
        // While a modal screen holds the panels the navigation stays on the screen and the focus with it; the
        // screen stack's pop hands the focus on (restore_focus).
        if (after == before)
        {
            return true;
        }
        focus(node_handle{});
        if (after.get() != nullptr)
        {
            focus_next(scenes, true);
        }
        return true;
    }

    void ui_pointer::restore_focus(const node_handle& saved, const node_handle& saved_panel)
    {
        forget_gone_surfaces();
        if (takes_focus_there(saved))
        {
            focus(saved);
            return;
        }
        // A panel activated since the screen put the focus away takes it on its first widget, as does one whose
        // focused widget went meanwhile; one the player had backed the focus off stays without it.
        const node_handle surface = navigation_surface();
        const bool backed_off = surface == saved_panel && saved == node_handle{};
        focus(surface.get() != nullptr && !backed_off ? first_focusable_on(surface) : node_handle{});
    }

    bool ui_pointer::takes_focus_there(const node_handle& widget) const
    {
        node* target = widget.get();
        auto [document, entry] = resolve(widget);
        if (entry == nullptr || !is_focusable(*entry) || target->scene() == nullptr)
        {
            return false;
        }
        // The node holding the widget's document, whose surface the document takes the focus on.
        node* holder = nullptr;
        target->scene()->each<ui_document_component>(
            [&holder, document](node& candidate, ui_document_component& component)
            {
                for (const std::shared_ptr<ui_document_state>& held : component.documents)
                {
                    if (held.get() == document)
                    {
                        holder = &candidate;
                    }
                }
            });
        const surface_scope scope{*this, navigation_surface()};
        return holder != nullptr && !document->closed && takes_document(*holder, *document);
    }

    node_handle ui_pointer::first_focusable_on(const node_handle& root) const
    {
        node* widgets = root.get();
        const auto* component = widgets != nullptr ? widgets->get_component<ui_document_component>() : nullptr;
        if (component == nullptr)
        {
            return node_handle{};
        }
        const surface_scope scope{*this, root};
        for (const std::shared_ptr<ui_document_state>& document : component->documents)
        {
            if (document->closed || !takes_document(*widgets, *document))
            {
                continue;
            }
            for (const ui_document_state::widget_entry& entry : document->widgets)
            {
                if (is_focusable(entry))
                {
                    return entry.node;
                }
            }
        }
        return node_handle{};
    }
} // namespace runtime
