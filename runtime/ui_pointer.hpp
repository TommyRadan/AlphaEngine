// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file ui_pointer.hpp
 * @brief The mouse pointer over the widgets of UI documents: hover, press,
 *        click and drag go to the topmost widget that takes them.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string_view>
#include <vector>

#include <core/event.hpp>
#include <core/export.hpp>
#include <core/math/ray.hpp>
#include <core/math/vec2.hpp>
#include <core/subscription.hpp>
#include <runtime/components/ui_document_component.hpp>
#include <runtime/node_handle.hpp>
#include <runtime/ui_navigation.hpp>
#include <runtime/ui_world_pointer.hpp>

namespace runtime
{
    struct engine_services;
    struct scene_manager;

    /**
     * @brief Routes the pointer to the widgets of every UI document of every
     *        loaded scene (rendering_engine/ui/widgets.hpp).
     *
     * Every pointer, wheel and key event goes first through the widget tree
     * as a @ref ui_input (runtime/ui_events.hpp): to the topmost widget
     * under the pointer, any widget with a visible element, or the one a
     * press captured, or for the keyboard the focused text field. Unless a
     * listener prevents its default, the widgets then react as below.
     *
     * The widget a pointer event goes to is the topmost one under it that
     * takes the pointer: a button, toggle or slider that is not disabled,
     * whose node is active and whose element is visible and contains the
     * point (inside its clip), the one painted last winning. Others — a
     * label over a button, the button's own parts — let it through. The
     * widget under the pointer is in the @c :hover state; a press puts it in
     * @c :pressed until the release, which clicks it (a toggle flips) when
     * the pointer is still over it; a slider takes the value under the
     * pointer along its track at the press and as it is dragged. A press on a
     * scroll or list view where no such widget takes it drags its content,
     * which keeps the speed it was let go at and slows to a stop; the wheel
     * scrolls the topmost scroll or list view under the pointer. An open
     * dialog is the scrim over everything painted before it: it holds the
     * pointer from those widgets, and a click on it is its own. A press
     * closes every open dropdown but the one it lands on. The tooltip of the
     * topmost widget under the pointer that has one shows once the pointer
     * has rested on it for @ref tooltip_delay seconds, and hides when it
     * leaves or presses.
     *
     * The pointer is on one surface at a time: the screen, or a world panel
     * (runtime/components/ui_panel_component.hpp), whose documents take it
     * in the pixels they are laid out in while the screen's pass it by, and
     * the other way round. A point of the screen is the screen's where a
     * screen widget takes a press there (@ref claims: a control, a scrolling
     * view, a dialog or a press listener); elsewhere the ray of the camera
     * whose view holds it (@c runtime::screen_ray: an inset's or a split
     * screen's own, else the active camera's) through it goes to the nearest
     * world panel it meets, at the point of its document it meets it
     * (runtime/ui_world_pointer.hpp). With a crosshair (@ref world_pointer)
     * that ray goes through the screen's centre while the screen's widgets
     * still take the cursor's point, so a game that locks the cursor at the
     * centre gets both there; in a side-by-side split screen the centre is
     * the border between the views, so a split screen's crosshairs cast
     * their own rays (@ref move_ray). A screen widget that takes no press (an
     * icon with a tooltip, a hover or wheel listener) passes a point over a
     * world panel to the panel, its hover, tooltip and wheel with it. A press
     * holds the pointer on the surface it began on until it ends, a panel's
     * following the ray on its plane off its quad; the hold is the
     * pointer's, not a finger's, so while one finger holds a surface every
     * other goes there too, and a release by any button or finger ends it.
     * A press on a panel that is destroyed, rebuilt or hidden ends there,
     * its widgets clicking nothing. A modal screen (@ref set_document_filter)
     * holds the world's panels as it holds the screen's documents under it.
     * The focus and the navigation move among the screen's widgets, or,
     * while a panel is active (@ref activate_panel) and no modal screen
     * holds it, among that panel's alone.
     *
     * Attached to an engine (@ref attach), it hears the mouse on the event
     * bus and converts its window points to the drawable's pixels; the
     * calls below take pixels directly, as a test drives it, and the ray
     * calls a ray in the world.
     */
    struct ALPHA_API ui_pointer
    {
        // The subscriptions do not copy, and MSVC instantiates every member of a class the shared engine exports.
        ui_pointer() = default;
        ui_pointer(const ui_pointer&) = delete;
        ui_pointer& operator=(const ui_pointer&) = delete;

        /**
         * @brief Subscribes to the mouse, finger and keyboard events of
         *        @p services' bus, against its window and scenes, and claims
         *        the presses the UI takes from @p services' input.
         */
        void attach(const engine_services& services);

        /** @brief Drops the subscriptions. */
        void detach();

        /**
         * @brief The pointer (@p pointer: 0 for the mouse, a finger's id plus
         *        1) moved to @p point, in pixels of a drawable @p drawable
         *        pixels large.
         */
        void move(scene_manager& scenes,
                  const core::math::vec2& point,
                  const core::math::vec2& drawable,
                  std::uint64_t pointer = 0);

        /**
         * @brief A mouse button, or with @p pointer a finger (its id plus 1),
         *        went down at @p point: the widget under it hears it
         *        (runtime/ui_events.hpp), then the primary button presses it.
         */
        void press(scene_manager& scenes,
                   const core::math::vec2& point,
                   const core::math::vec2& drawable,
                   core::mouse_key_code button = core::mouse_key_code::left,
                   std::uint64_t pointer = 0);

        /** @brief A mouse button or a finger went up at @p point; the widget its press captured hears it. */
        void release(scene_manager& scenes,
                     const core::math::vec2& point,
                     const core::math::vec2& drawable,
                     core::mouse_key_code button = core::mouse_key_code::left,
                     std::uint64_t pointer = 0);

        /**
         * @brief Whether a press at @p point, in drawable pixels, is the UI's:
         *        on a widget that takes the pointer (a control, a scroll or
         *        list view, an open dialog) or one inside it, or on a widget
         *        with a listener of @c pointer_down on it or an ancestor.
         *        The game's input actions hear no press the UI takes.
         */
        bool claims(scene_manager& scenes, const core::math::vec2& point, const core::math::vec2& drawable) const;

        /**
         * @brief The pointer (@p pointer) moved along @p ray, a ray in the
         *        world, as a gaze or a hand's laser does: onto the nearest
         *        world panel it meets, or, held by a press, the panel the
         *        press is on; off every widget where it meets none.
         */
        void move_ray(scene_manager& scenes, const core::math::dray& ray, std::uint64_t pointer = 0);

        /** @brief A button went down with the pointer along @p ray (@ref move_ray, @ref press). */
        void press_ray(scene_manager& scenes,
                       const core::math::dray& ray,
                       core::mouse_key_code button = core::mouse_key_code::left,
                       std::uint64_t pointer = 0);

        /** @brief A button went up with the pointer along @p ray (@ref move_ray, @ref release). */
        void release_ray(scene_manager& scenes,
                         const core::math::dray& ray,
                         core::mouse_key_code button = core::mouse_key_code::left,
                         std::uint64_t pointer = 0);

        /** @brief What the camera's ray into the world follows: the pointer (the default), the screen's centre or
         * nothing. */
        void set_world_pointer(ui_world_pointer_mode mode) noexcept
        {
            m_world_pointer = mode;
        }

        ui_world_pointer_mode world_pointer() const noexcept
        {
            return m_world_pointer;
        }

        /**
         * @brief The node of the world panel's widgets the pointer is on;
         *        empty on the screen, and from the next pointer event or
         *        update after the panel is destroyed, rebuilt or hidden.
         */
        const node_handle& pointer_panel() const noexcept
        {
            return m_pointer_surface;
        }

        /**
         * @brief Makes the world panel whose widgets are built under @p root
         *        (@c ui_panel_component::widgets_root) the one the focus and
         *        the navigation move in, taking the focus from the widget
         *        that had it and giving it to the panel's first, as a
         *        gamepad's player walks up to a terminal; an empty handle
         *        gives them back to the screen. A @ref cancel with nothing to
         *        close and nothing focused on the panel leaves it. While a
         *        modal screen holds the panel the navigation moves on the
         *        screen, and comes back to the panel when it goes; a change
         *        of the activation while the navigation stays on the screen
         *        leaves the focus alone, and the screen stack's pop gives it
         *        to the panel then (@ref restore_focus). False, changing
         *        nothing, for a panel destroyed or hidden.
         */
        bool activate_panel(scene_manager& scenes, const node_handle& root);

        /**
         * @brief The node of the active world panel's widgets, also while a
         *        modal screen holds it and the navigation moves on the
         *        screen; empty while no panel is activated, and once the
         *        panel is destroyed, rebuilt or hidden, which gives the
         *        navigation back to the screen at the next update.
         */
        const node_handle& active_panel() const noexcept
        {
            return m_navigation_surface;
        }

        /** @brief The topmost widget under the pointer, any widget; empty for none. */
        const node_handle& over() const noexcept
        {
            return m_over;
        }

        /** @brief The widget a press captured, which hears the pointer until the press ends; empty for none. */
        const node_handle& captured() const noexcept
        {
            return m_captured;
        }

        /**
         * @brief The wheel turned by @p delta notches (positive away from the
         *        user) at @p point: the topmost scroll or list view under it
         *        scrolls by @ref wheel_step points a notch.
         */
        void wheel(scene_manager& scenes, const core::math::vec2& point, const core::math::vec2& drawable, float delta);

        /**
         * @brief Advances the frame by @p seconds of real time: the scroll and
         *        list views move by their inertia, the one dragged follows the
         *        pointer and takes its speed for when it is let go, and every
         *        view places its content and binds its rows.
         */
        void update(scene_manager& scenes, float seconds);

        /** @brief Points a scroll view moves a notch of the wheel. */
        static constexpr float wheel_step = 48.0f;

        /** @brief Seconds the pointer rests on a widget before its tooltip shows. */
        static constexpr float tooltip_delay = 0.5f;

        /** @brief The node of the widget whose tooltip the pointer rests on; empty for none. */
        const node_handle& tooltip_owner() const noexcept
        {
            return m_tooltip_owner;
        }

        /** @brief The node of the widget under the pointer that takes it; empty for none. */
        const node_handle& hovered() const noexcept
        {
            return m_hovered;
        }

        /** @brief The node of the widget pressed and not yet released; empty for none. */
        const node_handle& pressed() const noexcept
        {
            return m_pressed;
        }

        /** @brief The widget that has the focus (and a text field, the keyboard); empty for none. */
        const node_handle& focused() const noexcept
        {
            return m_focused;
        }

        /**
         * @brief Gives the focus to the widget whose node is @p widget, a
         *        control that is not disabled and shows (@ref is_focusable),
         *        putting it in the @c :focus state and taking it from the one
         *        that had it; an empty handle, or a node of another widget,
         *        takes it from every widget. While a text field has it the
         *        window takes text input, its input method's candidates
         *        beside the caret.
         */
        void focus(const node_handle& widget);

        /**
         * @brief Gives the focus back after a modal screen goes: to @p saved
         *        when it lies where the navigation moves (the screen, or
         *        the active world panel); else to the active panel's
         *        first widget, unless it is @p saved_panel (the panel active
         *        as the screen put the focus away) and it saved nothing, so
         *        a panel the player had backed the focus off stays without
         *        it while one whose focused widget went takes it; else to
         *        none.
         */
        void restore_focus(const node_handle& saved, const node_handle& saved_panel = {});

        /** @brief Whether @p entry takes the focus: a control that is not disabled, whose node is active and whose
         * element shows. */
        static bool is_focusable(const ui_document_state::widget_entry& entry);

        /**
         * @brief Moves the focus by @p direction (x right, y down): to the
         *        widget its style names (@c nav-down: #quit), else to the
         *        nearest one that way (@ref navigate_rects); a slider steps
         *        its value left and right instead. With nothing focused it
         *        focuses the first widget that takes the focus. The focused
         *        widget hears it first as a @c navigate event, which may
         *        prevent it. False when the focus did not move.
         */
        bool navigate(scene_manager& scenes, const core::math::vec2& direction);

        /** @brief Moves the focus to the next (@p forward) or the previous widget in paint order, wrapping. */
        bool focus_next(scene_manager& scenes, bool forward);

        /**
         * @brief Presses the focused widget, after it hears a @c submit
         *        event: a text field emits @c submit, any other widget is
         *        clicked. False with nothing focused.
         */
        bool submit();

        /**
         * @brief Backs out, after the focused widget hears a @c cancel
         *        event: closes the open dropdowns (focusing the dropdown
         *        whose option had the focus), or takes the focus away.
         */
        bool cancel(scene_manager& scenes);

        /**
         * @brief Limits the pointer and the focus to the documents @p accepts
         *        takes (the screen stack's: runtime/ui_screens.hpp); an empty
         *        function takes them all.
         */
        void set_document_filter(std::function<bool(const ui_document_state&)> accepts);

        /** @brief Seconds a navigation direction is held before it repeats, and between repeats. */
        static constexpr float navigation_repeat_delay = 0.4f;
        static constexpr float navigation_repeat_interval = 0.1f;

        /** @brief A key pressed: Shift, Ctrl and Cmd are held, any other key edits the focused text field. */
        void key_down(core::key_code key);

        /** @brief A key released. */
        void key_up(core::key_code key);

        /** @brief Text the keyboard or an input method committed, typed into the focused text field. */
        void type(std::string_view text);

        /** @brief An input method's composition, shown in the focused text field at its caret. */
        void compose(std::string_view text, int cursor);

    private:
        // Where a point of the screen goes: the surface (a world panel's widgets' node, or empty for the screen)
        // and the point and drawable in its pixels.
        struct located
        {
            node_handle surface;
            core::math::vec2 point{0.0f, 0.0f};
            core::math::vec2 drawable{0.0f, 0.0f};
            // False for a ray that meets no panel: on no surface at all.
            bool on_surface{true};
        };

        // Sets the surface whose documents the pointer and the focus see while it lives.
        struct surface_scope
        {
            surface_scope(const ui_pointer& owner, const node_handle& surface);
            ~surface_scope();
            surface_scope(const surface_scope&) = delete;
            surface_scope& operator=(const surface_scope&) = delete;

            const ui_pointer& owner;
            node_handle saved;
        };

        // The surface a point of the screen is on, and where on it.
        located
        locate_point(scene_manager& scenes, const core::math::vec2& point, const core::math::vec2& drawable) const;
        // The surface a ray in the world is on, and where on it: off every surface where it meets no panel.
        located locate_ray(scene_manager& scenes, const core::math::dray& ray) const;
        // The ray of the camera whose view holds @p point (runtime::screen_ray), or the screen's centre for a
        // crosshair.
        std::optional<core::math::dray>
        world_ray(scene_manager& scenes, const core::math::vec2& point, const core::math::vec2& drawable) const;
        // The surface a held press stays on, and where on it @p ray puts the pointer.
        located held(const std::optional<core::math::dray>& ray) const;
        // Whether a press at @p point, in the pixels of the surface seen now, is the UI's (@ref claims).
        bool takes_press(scene_manager& scenes, const core::math::vec2& point, const core::math::vec2& drawable) const;
        // Whether the world panel whose widgets are under @p root has a document that takes the pointer now.
        bool panel_takes_pointer(const node_handle& root) const;
        // Holds the pointer on @p at's surface until the press ends, and lets go of it.
        void hold(const located& at);
        void let_go();
        // The surface the navigation moves on: the active panel, or the screen while none is or a modal screen holds
        // it.
        node_handle navigation_surface() const;
        // Forgets the panels destroyed, rebuilt or hidden: as the active one, the pointer's and a press's, ending the
        // press.
        void forget_gone_surfaces();
        // Whether the documents held by @p holder take the pointer and the focus on the surface they see now.
        bool takes_document(const node& holder, const ui_document_state& document) const;
        // Takes the pointer onto @p at's surface, where a move starts afresh.
        void enter(const located& at);

        // The pointer's events on the surface they are located on.
        void move_at(scene_manager& scenes,
                     const core::math::vec2& point,
                     const core::math::vec2& drawable,
                     std::uint64_t pointer);
        void press_at(scene_manager& scenes,
                      const core::math::vec2& point,
                      const core::math::vec2& drawable,
                      core::mouse_key_code button,
                      std::uint64_t pointer);
        void release_at(scene_manager& scenes,
                        const core::math::vec2& point,
                        const core::math::vec2& drawable,
                        core::mouse_key_code button,
                        std::uint64_t pointer);

        // The topmost widget at @p point that takes the pointer.
        node_handle
        topmost(scene_manager& scenes, const core::math::vec2& point, const core::math::vec2& drawable) const;

        // Hides the tooltip shown, if any, and restarts its wait.
        void hide_tooltip();

        // Runs @p visit on every UI document of every scene of @p scenes that takes input, or with @p all on every one.
        template<typename Visit>
        void each_document(scene_manager& scenes, Visit visit, bool all = false) const;

        // The topmost widget at @p point whose entry @p accepts takes, painted last.
        template<typename Accepts>
        node_handle topmost_where(scene_manager& scenes,
                                  const core::math::vec2& point,
                                  const core::math::vec2& drawable,
                                  Accepts accepts) const;

        // The topmost scroll or list view at @p point.
        node_handle topmost_scrollable(scene_manager& scenes,
                                       const core::math::vec2& point,
                                       const core::math::vec2& drawable) const;

        // Sets the slider whose node is @p slider to the value under @p point along its track.
        static void drag(const node_handle& slider, const core::math::vec2& point, const core::math::vec2& drawable);

        // The navigation actions (ui_up, ui_down, ui_left, ui_right, ui_next, ui_previous, ui_submit, ui_cancel).
        static constexpr std::size_t navigation_action_count = 8;

        // A widget that takes the focus, its document and index there, and its rect in drawable pixels.
        struct focus_candidate
        {
            node_handle node;
            ui_document_state* document{nullptr};
            std::size_t index{0};
            rendering_engine::ui::rect rect;
        };

        // Every widget that takes the focus, in paint order.
        std::vector<focus_candidate> focusables(scene_manager& scenes) const;

        // The focused widget's entry when it is a text field, else null.
        ui_document_state::widget_entry* focused_text_field() const;

        // Lays every rich label holding a prompt out again.
        void refresh_prompts(scene_manager& scenes) const;

        // Presses, and repeats while held, the navigation actions held this frame.
        void poll_navigation(scene_manager& scenes, float seconds);

        // Tells the window where the focused field's caret is, for an input method's candidates.
        void place_text_input();

        // Whether the widget whose node is @p widget takes the focus where the navigation moves.
        bool takes_focus_there(const node_handle& widget) const;

        // The first widget of the world panel whose widgets are under @p root that takes the focus; empty for none.
        node_handle first_focusable_on(const node_handle& root) const;

        // Window points to drawable pixels, and the drawable's size, through the attached window.
        std::optional<core::math::vec2> to_pixels(float x, float y, core::math::vec2& drawable) const;

        const engine_services* m_services{nullptr};
        std::vector<core::subscription> m_subscriptions;
        node_handle m_hovered;
        node_handle m_pressed;
        // The scroll or list view the pointer drags, where the pointer was, the points dragged since the last
        // update and the speed they made, in points a second.
        node_handle m_dragged;
        float m_drag_y{0.0f};
        float m_drag_motion{0.0f};
        float m_drag_speed{0.0f};
        // The widget whose tooltip the pointer rests on, how long it has, and whether it shows.
        node_handle m_tooltip_owner;
        float m_tooltip_time{0.0f};
        bool m_tooltip_shown{false};
        // The text field that has the keyboard, whether the pointer is selecting in it, and the modifiers held.
        node_handle m_focused;
        // The topmost widget under the pointer, the one a press captured, whether a press is held and its default
        // prevented, and where the pointer was last.
        node_handle m_over;
        node_handle m_captured;
        bool m_down{false};
        bool m_press_prevented{false};
        // The button and pointer of the press held, and whether its surface went, which ended it before its release.
        core::mouse_key_code m_press_button{core::mouse_key_code::left};
        std::uint64_t m_press_pointer{0};
        bool m_press_ended{false};
        core::math::vec2 m_last_point{0.0f, 0.0f};
        bool m_selecting{false};
        bool m_shift{false};
        bool m_command{false};
        // Whether each navigation action was down at the last update, and how long a direction has been held.
        std::array<bool, navigation_action_count> m_navigation_down{};
        std::array<float, navigation_action_count> m_navigation_held{};
        std::function<bool(const ui_document_state&)> m_document_filter;
        // The input's prompt revision the prompts were last laid out at.
        std::uint64_t m_prompt_revision{0};
        // The surface whose documents the calls under way see, the one the pointer is on, the one a press holds it
        // on with that surface's pixels, the one the navigation moves in, and what the world's ray follows.
        mutable node_handle m_surface;
        node_handle m_pointer_surface;
        // False once the surface the pointer is on goes, so the next one it is on starts its moves afresh.
        bool m_pointer_surface_known{true};
        bool m_held{false};
        node_handle m_capture_surface;
        core::math::vec2 m_capture_drawable{0.0f, 0.0f};
        node_handle m_navigation_surface;
        ui_world_pointer_mode m_world_pointer{ui_world_pointer_mode::pointer};
    };
} // namespace runtime
