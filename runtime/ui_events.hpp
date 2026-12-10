// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file ui_events.hpp
 * @brief The UI's input events and how they travel through a document's
 *        widgets: a capture phase down to the target, then a bubble phase
 *        back up.
 *
 * The engine's pointer (runtime/ui_pointer.hpp) turns the mouse, the
 * fingers and the keyboard into @ref ui_input events and dispatches each
 * to a target widget: for the pointer the topmost widget under it, clips
 * honoured, or the one that captured the pointer; for the keyboard the
 * widget that has the focus. @ref dispatch_ui_input walks the target's
 * ancestors in its document: first from the top-level widget down to the
 * target's parent, calling the listeners added for the capture phase, then
 * the target's own listeners, then from its parent back up, calling the
 * rest. A listener may stop the event there (@ref ui_input::stop),
 * prevent the widget's own reaction to it (@ref ui_input::prevent_default:
 * a button's click, a slider's drag), capture the pointer for the rest of
 * a press (@ref ui_input::capture_pointer).
 *
 * A press the UI takes reaches none of the game's input actions
 * (@c core::input::set_pointer_claim): one on a widget that takes the
 * pointer (a button, a toggle, a slider, a dropdown, a text field, a
 * scroll or list view, an open dialog's scrim) or one with a listener of
 * @c pointer_down on it or an ancestor; so do the keys typed while a text
 * field has the keyboard.
 *
 * Enter and leave go to their widget alone, without phases. A listener is
 * added from C++ through @c ui_instance::listen or
 * @ref ui_document_state::listen, and from Lua through @c widget:on with
 * the event's name (@ref ui_input_name).
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>

#include <core/event.hpp>
#include <core/export.hpp>
#include <core/math/vec2.hpp>
#include <runtime/node_handle.hpp>

namespace runtime
{
    struct ui_document_state;

    /** @brief What a @ref ui_input reports. */
    enum class ui_input_type
    {
        /** @brief A mouse button or a finger pressed on the widget. */
        pointer_down,
        /** @brief A mouse button or a finger let go; at the widget the press captured, else the one under it. */
        pointer_up,
        /** @brief The pointer moved over the widget. */
        pointer_move,
        /** @brief The pointer came over the widget (to it alone). */
        pointer_enter,
        /** @brief The pointer left the widget (to it alone). */
        pointer_leave,
        /** @brief The wheel turned over the widget. */
        wheel,
        /** @brief The pointer moved while pressed, at the widget the press captured. */
        drag,
        /** @brief A key pressed while the widget has the focus. */
        key_down,
        /** @brief A key let go while the widget has the focus. */
        key_up,
        /** @brief Text typed while the widget has the focus. */
        text,
        /** @brief A move of the focus by direction (runtime/ui_pointer.hpp). */
        navigate,
        /** @brief The focused widget activated (Enter, the gamepad's accept button). */
        submit,
        /** @brief Backing out (Escape, the gamepad's back button). */
        cancel,
        /** @brief The widget took the focus. */
        focus,
        /** @brief The widget lost the focus. */
        blur,
    };

    /**
     * @brief The name scripts give @p type: @c "pointer_down", @c "pointer_up",
     *        @c "pointer_move", @c "pointer_enter", @c "pointer_leave",
     *        @c "wheel", @c "drag", @c "key_down", @c "key_up", @c "text",
     *        @c "navigate", @c "submit", @c "cancel", @c "focus" or @c "blur".
     */
    ALPHA_API std::string_view ui_input_name(ui_input_type type);

    /** @brief The type @ref ui_input_name names @p name, or nothing. */
    ALPHA_API std::optional<ui_input_type> ui_input_from_name(std::string_view name);

    /** @brief Where in its journey an event is. */
    enum class ui_phase
    {
        /** @brief On the way down, at an ancestor of the target. */
        capture,
        /** @brief At the target. */
        target,
        /** @brief On the way back up, at an ancestor of the target. */
        bubble,
    };

    /** @brief One input event of the UI, as its listeners get it (see the file comment). */
    struct ui_input
    {
        ui_input_type type{ui_input_type::pointer_down};
        ui_phase phase{ui_phase::target};
        /** @brief The widget it is dispatched to, by name in its document and by node. */
        std::string target;
        node_handle target_node;
        /** @brief The widget whose listener is running. */
        std::string current;
        node_handle current_node;
        /** @brief Where the pointer is, in drawable pixels. */
        core::math::vec2 position{0.0f, 0.0f};
        /** @brief How far the pointer moved, or the wheel turned (its notches, y up). */
        core::math::vec2 delta{0.0f, 0.0f};
        /** @brief The pointer: 0 for the mouse, a finger's id plus 1 for a finger. */
        std::uint64_t pointer{0};
        /** @brief The mouse button. */
        core::mouse_key_code button{core::mouse_key_code::left};
        /** @brief The key (the layout's). */
        core::key_code key{core::key_code::unknown};
        /** @brief The text typed. */
        std::string text;
        /** @brief A navigation's direction: x right, y down; a tab order step is (1, 0) or (-1, 0) with @ref text
         * "tab". */
        core::math::vec2 direction{0.0f, 0.0f};

        /** @brief Ends the event's journey after the listeners at the current widget. */
        void stop()
        {
            m_stopped = true;
        }
        bool stopped() const noexcept
        {
            return m_stopped;
        }

        /** @brief Keeps the widget's own reaction from happening (a button's click, a slider's drag). */
        void prevent_default()
        {
            m_default_prevented = true;
        }
        bool default_prevented() const noexcept
        {
            return m_default_prevented;
        }

        /** @brief Sends the pointer's events to the current widget until the press ends. */
        void capture_pointer()
        {
            m_capture = current_node;
        }
        const node_handle& captured() const noexcept
        {
            return m_capture;
        }

    private:
        bool m_stopped{false};
        bool m_default_prevented{false};
        node_handle m_capture;
    };

    /** @brief A function listening to one type of a widget's input events. */
    struct ui_input_listener
    {
        ui_input_type type{ui_input_type::pointer_down};
        /** @brief Called in the capture phase (on the way down) rather than at the target and on the way up. */
        bool capture{false};
        std::function<void(ui_input&)> handler;
    };

    /**
     * @brief Dispatches @p event to the widget at @p target in @p document's
     *        paint order: the capture phase, the target, the bubble phase
     *        (see the file comment), each listener then each event of the
     *        engine's bus (@ref ui_input_dispatch) for scripts. Enter and
     *        leave reach the target alone.
     * @return Whether any listener heard it.
     */
    ALPHA_API bool dispatch_ui_input(ui_document_state& document, std::size_t target, ui_input& event);

    /**
     * @brief A @ref ui_input at one widget, emitted on the engine's bus as
     *        @ref dispatch_ui_input reaches it, after that widget's C++
     *        listeners: how scripts hear it (Lua's @c widget:on). Its
     *        listeners may change the event: stop it, prevent its default.
     */
    struct ui_input_dispatch
    {
        ui_input* event{nullptr};
        /** @brief Whether a script heard it; its listener sets it. */
        bool* heard{nullptr};
    };
} // namespace runtime
