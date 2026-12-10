// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <runtime/ui_events.hpp>

#include <array>
#include <utility>
#include <vector>

#include <core/event_engine.hpp>
#include <runtime/components/ui_document_component.hpp>

namespace runtime
{
    namespace
    {
        constexpr std::array<std::pair<ui_input_type, std::string_view>, 15> names{{
            {ui_input_type::pointer_down, "pointer_down"},
            {ui_input_type::pointer_up, "pointer_up"},
            {ui_input_type::pointer_move, "pointer_move"},
            {ui_input_type::pointer_enter, "pointer_enter"},
            {ui_input_type::pointer_leave, "pointer_leave"},
            {ui_input_type::wheel, "wheel"},
            {ui_input_type::drag, "drag"},
            {ui_input_type::key_down, "key_down"},
            {ui_input_type::key_up, "key_up"},
            {ui_input_type::text, "text"},
            {ui_input_type::navigate, "navigate"},
            {ui_input_type::submit, "submit"},
            {ui_input_type::cancel, "cancel"},
            {ui_input_type::focus, "focus"},
            {ui_input_type::blur, "blur"},
        }};
    } // namespace

    std::string_view ui_input_name(ui_input_type type)
    {
        for (const auto& [value, name] : names)
        {
            if (value == type)
            {
                return name;
            }
        }
        return "pointer_down";
    }

    std::optional<ui_input_type> ui_input_from_name(std::string_view name)
    {
        for (const auto& [value, text] : names)
        {
            if (text == name)
            {
                return value;
            }
        }
        return std::nullopt;
    }

    bool dispatch_ui_input(ui_document_state& document, std::size_t target, ui_input& event)
    {
        if (target >= document.widgets.size())
        {
            return false;
        }
        // The target's ancestors, the top-level widget first.
        std::vector<std::size_t> path;
        for (std::size_t index = target; index < document.widgets.size(); index = document.widgets[index].parent)
        {
            path.push_back(index);
        }
        std::vector<std::size_t> down{path.rbegin(), path.rend()};
        event.target = document.widgets[target].name;
        event.target_node = document.widgets[target].node;

        bool heard = false;
        // Runs the listeners of the widget at @p index for @p phase; false once the event is stopped.
        const auto visit = [&document, &event, &heard](std::size_t index, ui_phase phase)
        {
            const ui_document_state::widget_entry& entry = document.widgets[index];
            event.phase = phase;
            event.current = entry.name;
            event.current_node = entry.node;
            // A listener may add listeners: they run over the list as it is now.
            const std::vector<ui_input_listener> listeners = entry.listeners;
            for (const ui_input_listener& listener : listeners)
            {
                if (listener.type == event.type && listener.handler &&
                    (phase == ui_phase::target || listener.capture == (phase == ui_phase::capture)))
                {
                    listener.handler(event);
                    heard = true;
                }
            }
            if (document.events != nullptr)
            {
                bool scripts = false;
                document.events->emit<ui_input_dispatch>(ui_input_dispatch{&event, &scripts});
                heard = heard || scripts;
            }
            return !event.stopped();
        };

        if (event.type == ui_input_type::pointer_enter || event.type == ui_input_type::pointer_leave)
        {
            visit(target, ui_phase::target);
            return heard;
        }
        for (std::size_t step = 0; step + 1 < down.size(); ++step)
        {
            if (!visit(down[step], ui_phase::capture))
            {
                return heard;
            }
        }
        if (!visit(target, ui_phase::target))
        {
            return heard;
        }
        for (std::size_t step = down.size() - 1; step > 0; --step)
        {
            if (!visit(down[step - 1], ui_phase::bubble))
            {
                return heard;
            }
        }
        return heard;
    }
} // namespace runtime
