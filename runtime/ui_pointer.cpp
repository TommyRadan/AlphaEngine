// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <runtime/ui_pointer.hpp>

#include <cstddef>
#include <string>

#include <core/event.hpp>
#include <core/event_engine.hpp>
#include <platform/window.hpp>
#include <rendering_engine/render_world.hpp>
#include <rendering_engine/ui/layout_rect.hpp>
#include <rendering_engine/ui/panel.hpp>
#include <rendering_engine/ui/widgets.hpp>
#include <runtime/components/ui_element_component.hpp>
#include <runtime/engine_services.hpp>
#include <runtime/node.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_manager.hpp>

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
        m_subscriptions.push_back(services.events->subscribe<core::mouse_move>(
            [this](const core::mouse_move& event)
            {
                math::vec2 drawable;
                if (const std::optional<math::vec2> point = to_pixels(event.m_x, event.m_y, drawable))
                {
                    move(*m_services->scenes, *point, drawable);
                }
            }));
        m_subscriptions.push_back(services.events->subscribe<core::mouse_key_down>(
            [this](const core::mouse_key_down& event)
            {
                math::vec2 drawable;
                const std::optional<math::vec2> point = to_pixels(event.m_x, event.m_y, drawable);
                if (event.m_key_code == core::mouse_key_code::left && point)
                {
                    press(*m_services->scenes, *point, drawable);
                }
            }));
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
                if (event.m_key_code == core::mouse_key_code::left && point)
                {
                    release(*m_services->scenes, *point, drawable);
                }
            }));
    }

    void ui_pointer::detach()
    {
        focus(node_handle{});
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
                                          Accepts accepts)
    {
        const ui::rect area = ui::drawable_rect(drawable);
        node_handle found;
        std::size_t found_order = 0;
        std::size_t order = 0;
        for (std::size_t index = 0; index < scenes.scene_count(); ++index)
        {
            scene& target = scenes.scene_at(index);
            target.each<ui_document_component>(
                [&](node&, ui_document_component& component)
                {
                    for (const std::shared_ptr<ui_document_state>& document : component.documents)
                    {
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
    void ui_pointer::each_document(scene_manager& scenes, Visit visit)
    {
        for (std::size_t index = 0; index < scenes.scene_count(); ++index)
        {
            scenes.scene_at(index).each<ui_document_component>(
                [&visit](node&, ui_document_component& component)
                {
                    for (const std::shared_ptr<ui_document_state>& document : component.documents)
                    {
                        visit(*document);
                    }
                });
        }
    }

    void ui_pointer::move(scene_manager& scenes, const math::vec2& point, const math::vec2& drawable)
    {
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
        if (m_pressed.get() != nullptr)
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

    void ui_pointer::wheel(scene_manager& scenes, const math::vec2& point, const math::vec2& drawable, float delta)
    {
        const node_handle view = topmost_scrollable(scenes, point, drawable);
        if (auto [document, entry] = resolve(view); entry != nullptr)
        {
            entry->scroll.velocity = 0.0f;
            document->scroll_by(*entry, -delta * wheel_step);
        }
    }

    void ui_pointer::press(scene_manager& scenes, const math::vec2& point, const math::vec2& drawable)
    {
        move(scenes, point, drawable);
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
        each_document(scenes, [&keep](ui_document_state& document) { document.close_dropdowns(keep); });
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

    void ui_pointer::release(scene_manager& scenes, const math::vec2& point, const math::vec2& drawable)
    {
        move(scenes, point, drawable);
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
        if (pressed == m_hovered)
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
        const node_handle wanted = entry != nullptr && entry->edit != nullptr ? field : node_handle{};
        if (wanted == m_focused)
        {
            return;
        }
        if (auto [old_document, old_entry] = resolve(m_focused); old_entry != nullptr)
        {
            old_document->set_focused(*old_entry, false);
        }
        m_focused = wanted;
        m_selecting = false;
        if (entry != nullptr && wanted.get() != nullptr)
        {
            document->set_focused(*entry, true);
        }
        if (m_services != nullptr && m_services->window != nullptr && m_services->window->is_open())
        {
            m_services->window->set_text_input(m_focused.get() != nullptr);
        }
        place_text_input();
    }

    void ui_pointer::place_text_input()
    {
        auto [document, entry] = resolve(m_focused);
        if (entry == nullptr || m_services == nullptr || m_services->window == nullptr ||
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
        case core::key_code::escape:
            focus(node_handle{});
            return;
        default:
            break;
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
    }

    void ui_pointer::type(std::string_view text)
    {
        if (auto [document, entry] = resolve(m_focused); entry != nullptr && !m_command)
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

    void ui_pointer::update(scene_manager& scenes, float seconds)
    {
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
        each_document(scenes, [this, seconds](ui_document_state& document) { document.tick(seconds, m_dragged); });
    }
} // namespace runtime
