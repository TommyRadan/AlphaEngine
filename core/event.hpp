// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file event.hpp
 * @brief Built-in event value types broadcast through the event bus.
 *
 * Every event is an ordinary value type — there is no shared base class.
 * The @ref core::event_bus is keyed on each type's @ref core::type_key,
 * so game modules can define their own event structs and dispatch them
 * through the same bus without modifying this header, and an event type
 * one binary emits reaches the listeners another subscribed.
 *
 * Events carry what happens — input, window changes, collisions, a quit
 * request — never the frame's ticking: what runs every frame or every fixed
 * step, and in which order, is the @c runtime::scheduler's schedule.
 */

#pragma once

#include <cstdint>
#include <string>

namespace core
{
    /**
     * @brief Keyboard key identifiers.
     *
     * Values are engine-owned and dense: the window layer translates the
     * platform key into this enum and reports any key it has no name for
     * as @ref key_code::unknown rather than casting it through. A key is
     * named after the label it carries on a US QWERTY keyboard; whether a
     * value means the physical position or the active layout's label
     * depends on the field it is read from (see @ref key_down). Left- and
     * right-hand modifiers are distinct so a caller can tell them apart or
     * treat them alike.
     */
    enum class key_code
    {
        unknown = 0,

        // Letters
        a,
        b,
        c,
        d,
        e,
        f,
        g,
        h,
        i,
        j,
        k,
        l,
        m,
        n,
        o,
        p,
        q,
        r,
        s,
        t,
        u,
        v,
        w,
        x,
        y,
        z,

        // Top-row digits
        num_0,
        num_1,
        num_2,
        num_3,
        num_4,
        num_5,
        num_6,
        num_7,
        num_8,
        num_9,

        // Function keys
        f1,
        f2,
        f3,
        f4,
        f5,
        f6,
        f7,
        f8,
        f9,
        f10,
        f11,
        f12,

        // Editing and whitespace
        enter,
        escape,
        backspace,
        tab,
        space,
        insert,
        del,
        home,
        end,
        page_up,
        page_down,

        // Arrows
        left,
        right,
        up,
        down,

        // Modifiers
        left_shift,
        right_shift,
        left_ctrl,
        right_ctrl,
        left_alt,
        right_alt,
        left_gui,
        right_gui,

        // Locks and system keys
        caps_lock,
        num_lock,
        scroll_lock,
        print_screen,
        pause,
        menu,

        // Punctuation (US-layout labels)
        minus,
        equals,
        left_bracket,
        right_bracket,
        backslash,
        semicolon,
        apostrophe,
        grave,
        comma,
        period,
        slash,

        // Keypad
        keypad_0,
        keypad_1,
        keypad_2,
        keypad_3,
        keypad_4,
        keypad_5,
        keypad_6,
        keypad_7,
        keypad_8,
        keypad_9,
        keypad_divide,
        keypad_multiply,
        keypad_minus,
        keypad_plus,
        keypad_enter,
        keypad_period,
        keypad_equals,

        count /**< Number of named keys; not a key. */
    };

    /** @brief Mouse button identifiers. */
    enum class mouse_key_code
    {
        left,
        right,
        middle,
        x1, /**< First extra (thumb / "back") button. */
        x2, /**< Second extra (thumb / "forward") button. */
    };

    /**
     * @brief Gamepad button identifiers in the standard (Xbox-style)
     *        gamepad layout. Face buttons are positional: @c south is the
     *        Xbox A / PlayStation cross button.
     */
    enum class gamepad_button_code
    {
        unknown = 0,
        south,
        east,
        west,
        north,
        back,
        guide,
        start,
        left_stick,
        right_stick,
        left_shoulder,
        right_shoulder,
        dpad_up,
        dpad_down,
        dpad_left,
        dpad_right,
        misc1,
        right_paddle1,
        left_paddle1,
        right_paddle2,
        left_paddle2,
        touchpad,
        misc2,
        misc3,
        misc4,
        misc5,
        misc6,
    };

    /** @brief Gamepad axis identifiers. */
    enum class gamepad_axis_code
    {
        unknown = 0,
        left_x,
        left_y,
        right_x,
        right_y,
        left_trigger,
        right_trigger,
    };

    /** @brief Broadcast once after all subsystems have been initialized. */
    struct engine_start
    {
    };

    /** @brief Broadcast once as the main loop is tearing down. */
    struct engine_stop
    {
    };

    /** @brief Signals the user requested application termination. */
    struct quit_requested
    {
    };

    /**
     * @brief Key release. The fields name the key the way @ref key_down's do.
     */
    struct key_up
    {
        key_code m_key_code;                           /**< The physical key, as on @ref key_down. */
        key_code m_layout_key_code{key_code::unknown}; /**< The layout's key, as on @ref key_down. */
    };

    /**
     * @brief Key press.
     *
     * @ref m_key_code is the physical key position, named after the key at
     * that position on a US QWERTY keyboard, so a gameplay binding stays on
     * the same physical keys under AZERTY, Dvorak or any other layout.
     * @ref m_layout_key_code is the key the active layout puts there (the
     * label the user sees), for text and UI shortcuts. Either is
     * @ref key_code::unknown for a key the engine does not name.
     *
     * Holding a key repeats the event at the OS repeat rate with
     * @ref m_repeat set; core::input ignores those, so a held key reports
     * one press.
     */
    struct key_down
    {
        key_code m_key_code;
        key_code m_layout_key_code{key_code::unknown};
        bool m_repeat{false}; /**< True for an OS key-repeat of a key already held. */
    };

    /**
     * @brief Mouse button release.
     *
     * @ref m_x and @ref m_y are the cursor position at the time of the
     * release, in window coordinates (logical points, origin top-left).
     */
    struct mouse_key_up
    {
        mouse_key_code m_key_code;
        float m_x;
        float m_y;
        bool m_from_touch{false}; /**< Whether the OS made it from a finger, which @ref finger_up also reports. */
    };

    /**
     * @brief Mouse button press.
     *
     * @ref m_x and @ref m_y are the cursor position at the time of the
     * press, in window coordinates (logical points, origin top-left).
     */
    struct mouse_key_down
    {
        mouse_key_code m_key_code;
        float m_x;
        float m_y;
        bool m_from_touch{false}; /**< Whether the OS made it from a finger, which @ref finger_down also reports. */
    };

    /**
     * @brief Mouse motion event.
     *
     * Carries both the relative motion since the previous report and the
     * absolute cursor position. Deltas keep their sub-pixel fraction so
     * slow drags on high-resolution or scaled mice are not truncated away;
     * in relative mouse mode the position stays where the cursor was
     * locked. All values are in window coordinates (logical points).
     * The window merges the OS's consecutive motion reports into one
     * event (deltas summed, the last position kept), so there is at most
     * one between any two other input events.
     */
    struct mouse_move
    {
        float m_delta_x;          /**< Horizontal motion since the previous report. */
        float m_delta_y;          /**< Vertical motion since the previous report. */
        float m_x;                /**< Cursor x position, relative to the window. */
        float m_y;                /**< Cursor y position, relative to the window. */
        bool m_from_touch{false}; /**< Whether the OS made it from a finger, which @ref finger_motion also reports. */
    };

    /**
     * @brief A finger touched the window: which finger (an id unique while
     *        it stays down) and where, in window coordinates (logical
     *        points, as the mouse's).
     */
    struct finger_down
    {
        std::uint64_t m_finger{0};
        float m_x{0.0f};
        float m_y{0.0f};
    };

    /** @brief A finger left the window, where it was last, as @ref finger_down reports it. */
    struct finger_up
    {
        std::uint64_t m_finger{0};
        float m_x{0.0f};
        float m_y{0.0f};
    };

    /** @brief A finger moved on the window, to where and by how much, in window coordinates. */
    struct finger_motion
    {
        std::uint64_t m_finger{0};
        float m_x{0.0f};
        float m_y{0.0f};
        float m_delta_x{0.0f};
        float m_delta_y{0.0f};
    };

    /**
     * @brief Mouse wheel event.
     *
     * @ref m_delta_y is positive when scrolled away from the user and
     * negative toward the user; @ref m_delta_x is positive to the right.
     * Precision wheels and trackpads report fractional amounts. The
     * cursor position at the time of the scroll is carried as well so UI
     * can route the scroll to the widget under the pointer.
     */
    struct mouse_wheel
    {
        float m_delta_x; /**< Horizontal scroll amount. */
        float m_delta_y; /**< Vertical scroll amount. */
        float m_x;       /**< Cursor x position, relative to the window. */
        float m_y;       /**< Cursor y position, relative to the window. */
    };

    /**
     * @brief Text input event: committed text from the keyboard or IME,
     *        UTF-8 encoded. Only delivered while text input is enabled via
     *        @c platform::window::set_text_input.
     */
    struct text_input
    {
        std::string m_text;
    };

    /**
     * @brief The text an input method is composing, not yet committed:
     *        UTF-8, with the composition's own cursor at @ref m_start
     *        codepoints and @ref m_length of them selected. An empty
     *        @ref m_text ends the composition. Only delivered while text
     *        input is enabled; what it commits comes as a @ref text_input.
     */
    struct text_editing
    {
        std::string m_text;
        std::int32_t m_start{0};
        std::int32_t m_length{0};
    };

    /**
     * @brief The window's drawable changed size.
     *
     * Emitted for a user resize, a DPI-scale change, or a move onto a
     * display with a different scale. @ref m_width / @ref m_height are the
     * logical window size (the coordinate space of the mouse events);
     * @ref m_pixel_width / @ref m_pixel_height are the drawable size in
     * pixels, which is what the swapchain and render targets use. On a
     * high-density display the two differ by the display scale.
     */
    struct window_resized
    {
        std::uint32_t m_width;
        std::uint32_t m_height;
        std::uint32_t m_pixel_width;
        std::uint32_t m_pixel_height;
    };

    /** @brief Keyboard focus moved onto (@c true) or away from (@c false) the window. */
    struct window_focus
    {
        bool m_gained;
    };

    /**
     * @brief The HDR state of the display the window is on may have
     *        changed: the system's HDR mode, its SDR white level or its
     *        headroom changed, or the window moved onto another display.
     *        The window reports the new state (@c platform::window::hdr_state).
     */
    struct window_hdr_changed
    {
    };

    /** @brief The window was minimized (@c true) or restored from minimized (@c false). */
    struct window_minimized
    {
        bool m_minimized;
    };

    /**
     * @brief The game was suspended: its window hidden (a browser tab in the
     *        background) or minimised, or the application sent to the
     *        background. Game time and the audio stop until @ref app_resumed.
     */
    struct app_suspended
    {
    };

    /** @brief The game came back from @ref app_suspended; game time and the audio go on. */
    struct app_resumed
    {
    };

    /**
     * @brief The window entered (@c true) or left (@c false) fullscreen,
     *        whether the game asked for it or the user left it (Escape, the
     *        browser's own UI).
     */
    struct window_fullscreen
    {
        bool m_fullscreen;
    };

    /**
     * @brief The user left the pointer lock relative mouse mode holds
     *        (Escape, the browser's own UI) while the game still asked for
     *        it; relative mouse mode is off from here, until the game asks
     *        for it again (from a click's handler, in a browser).
     */
    struct pointer_lock_lost
    {
    };

    /**
     * @brief The audio output plays: in a browser, which keeps a page's audio
     *        suspended until a user gesture, after the first click, key or
     *        touch; elsewhere at the first frame. Emitted once.
     */
    struct audio_unlocked
    {
    };

    /**
     * @brief The window manager asked for the window to be closed (close
     *        button, Alt+F4, ...). @ref quit_requested follows when it is
     *        the last window; this event lets a listener react to the
     *        request itself.
     */
    struct window_close_requested
    {
    };

    /** @brief A gamepad was connected. @ref m_id identifies it in later events. */
    /** @brief The family of a gamepad, whose buttons a prompt draws: its maker's layout and labels. */
    enum class gamepad_family
    {
        unknown,
        xbox,
        playstation,
        nintendo,
    };

    struct gamepad_connected
    {
        std::uint32_t m_id; /**< Platform joystick instance id, unique for the session. */
        /**
         * Identifies the physical device across a disconnect, where @ref m_id
         * does not (the platform never reuses an instance id): its GUID, plus
         * its serial number when the device reports one. Empty when unknown.
         */
        std::string m_device_key{};
        gamepad_family m_family{gamepad_family::unknown}; /**< Whose buttons the pad has, as the platform knows it. */
    };

    /** @brief The gamepad with id @ref m_id was disconnected. */
    struct gamepad_disconnected
    {
        std::uint32_t m_id;
    };

    /** @brief A gamepad button was pressed or released. */
    struct gamepad_button
    {
        std::uint32_t m_id;
        gamepad_button_code m_button;
        bool m_pressed;
    };

    /**
     * @brief A gamepad axis moved. Sticks report @ref m_value in [-1, 1]
     *        (y grows downward), triggers in [0, 1].
     */
    struct gamepad_axis
    {
        std::uint32_t m_id;
        gamepad_axis_code m_axis;
        float m_value;
    };

    /**
     * @brief A gamepad's owning local player changed: assigned (on connect or through
     *        @c core::input::assign_gamepad), reassigned, or unassigned (on disconnect or through
     *        @c core::input::unassign_gamepad). Either player field is -1 when the gamepad had, or now has,
     *        no player.
     */
    struct gamepad_assignment_changed
    {
        std::uint32_t m_id;
        int m_previous_player;
        int m_player;
    };
} // namespace core
