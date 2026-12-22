// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file window.hpp
 * @brief SDL-backed OS window owner; source of input events.
 */

#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include <core/export.hpp>
#include <platform/app_suspension.hpp>
#include <platform/pointer_lock.hpp>

// SDL's event record, which the window's event watch is handed.
union SDL_Event; // NOLINT(readability-identifier-naming): SDL names its own type

struct SDL_Window;
struct SDL_Gamepad;

namespace core
{
    struct event_bus;
} // namespace core

namespace platform
{
    struct window_settings;

    /** @brief Custom deleter that destroys an @c SDL_Window via @c SDL_DestroyWindow. */
    struct ALPHA_API sdl_window_deleter
    {
        void operator()(SDL_Window* w) const noexcept;
    };

    /** @brief Custom deleter that closes an @c SDL_Gamepad via @c SDL_CloseGamepad. */
    struct ALPHA_API sdl_gamepad_deleter
    {
        void operator()(SDL_Gamepad* gamepad) const noexcept;
    };

    /** @brief RAII-owning handle to an @c SDL_Window. */
    using sdl_window_handle = std::unique_ptr<SDL_Window, sdl_window_deleter>;

    /** @brief RAII-owning handle to an opened @c SDL_Gamepad. */
    using sdl_gamepad_handle = std::unique_ptr<SDL_Gamepad, sdl_gamepad_deleter>;

    /** @brief The open gamepads, keyed by their platform joystick instance id. */
    using gamepad_map = std::unordered_map<std::uint32_t, sdl_gamepad_handle>;

    /** @brief Severity of a message box shown through @ref window::show_message. */
    enum class message_severity
    {
        information,
        warning,
        error,
    };

    /** @brief A window size, in either logical points or pixels depending on the accessor. */
    struct window_extent
    {
        std::uint32_t width{0};
        std::uint32_t height{0};
    };

    /** @brief How far in from each edge of a drawable something lies, in pixels. */
    struct window_insets
    {
        float top{0.0f};
        float right{0.0f};
        float bottom{0.0f};
        float left{0.0f};
    };

    /**
     * @brief What the window system reports about the HDR state of the
     *        display a window is on. A zero value is unknown.
     */
    struct window_hdr_state
    {
        /** @brief The display shows HDR content now (the system's HDR mode is on). */
        bool enabled{false};
        /** @brief The luminance of SDR white, in nits. */
        float sdr_white_nits{0.0f};
        /** @brief The brightest the display shows over SDR white, as a ratio (1 without HDR). */
        float headroom{0.0f};
    };

    /** @brief The input classes an @ref event_filter is capturing. */
    struct input_capture
    {
        /** @brief Key and text-input events are withheld from the engine. */
        bool keyboard{false};

        /** @brief Mouse button, motion and wheel events are withheld from the engine. */
        bool mouse{false};
    };

    /**
     * @brief Sees every OS event before @ref window::tick translates it.
     *
     * @p native_event points at the platform's own event record (an
     * @c SDL_Event) and is valid for the call only. The filter returns the
     * input classes it is capturing once it has seen the event; the window
     * then emits no engine event of those classes for it. Window, gamepad
     * and quit events always reach the engine.
     */
    using event_filter = std::function<input_capture(const void* native_event)>;

    /**
     * @brief Told at once, as SDL raises the event, that the game was
     *        suspended (@c true: its window hidden or minimised, or the
     *        application sent to the background) or resumed. In a browser a
     *        hidden tab runs no frame, so what must stop with it (the audio)
     *        stops here rather than in the next frame. It runs where SDL
     *        raises the event: on the desktop and in a browser, the main
     *        thread.
     */
    using suspend_handler = std::function<void(bool suspended)>;

    /**
     * @brief Owns the application window and pumps OS input.
     *
     * Owned by @ref runtime::engine, which brings it up before the GPU
     * device and takes it down after. The window is held as a
     * @c std::unique_ptr with an SDL-specific deleter, so its lifetime
     * is strictly tied to this instance — @ref init creates it and
     * @ref quit (or destruction) releases it. Gamepads are
     * opened as they connect and closed as they disconnect (or at
     * @ref quit). All methods must be invoked from the main thread.
     */
    struct ALPHA_API window
    {
        window();

        /**
         * @brief Initializes SDL video (and the gamepad subsystem) and
         *        creates the window using the dimensions and flags in
         *        @p settings, as a Vulkan or Metal window when
         *        @c vulkan_surface or @c metal_view asks for one. A zero
         *        width or height ("match the display", the release default)
         *        is resolved against the primary display once video is up
         *        and written back to @p settings.
         *
         * The window is resizable and requests a high-pixel-density
         * drawable, so @ref pixel_size may exceed @ref size on scaled
         * displays. A failed gamepad init only logs a warning.
         * @throws std::runtime_error if SDL video init or window creation fails.
         */
        void init(window_settings& settings);

        /**
         * @brief Brings up SDL's events subsystem alone, with no window,
         *        video or gamepad: a headless engine's (a dedicated
         *        server's).
         *
         * @ref tick still pumps the event queue, so SIGINT and SIGTERM,
         * which SDL turns into a quit event, still end the run; there is no
         * window to report on, so @ref pixel_size is 0x0 and
         * @ref is_minimized is false.
         * @throws std::runtime_error if SDL's events subsystem fails to start.
         */
        void init_headless();

        /**
         * @brief Whether the window is up: created by @ref init, or brought up headless by @ref init_headless.
         *
         * What tells a running engine from one never brought up (a unit test's): the engine starts the window
         * before the GPU device and the renderer.
         */
        bool is_open() const noexcept
        {
            return m_window != nullptr || m_headless;
        }

        /** @brief Whether @ref init_headless brought the window up. */
        bool is_headless() const noexcept
        {
            return m_headless;
        }

        /** @brief Closes open gamepads, destroys the window and shuts down SDL video (or, headless, SDL's events). */
        void quit();

        /**
         * @brief Pumps the SDL event queue and translates OS input into
         *        engine events emitted on @p events.
         *
         * Keyboard, mouse (buttons, motion, wheel), text input, window
         * (resize, focus, minimize, close) and gamepad events are
         * forwarded; every event passes the @ref event_filter first, and
         * the input classes it is capturing are skipped. Buttons and keys
         * the engine has no name for are dropped rather than emitted with
         * a guessed code.
         *
         * Variable-rate: call once per rendered frame. The fixed steps
         * are driven separately, by the engine's scheduler.
         */
        void tick(core::event_bus& events);

        /**
         * @brief Installs the filter every event passes before @ref tick
         *        translates it, replacing any earlier one; an empty filter
         *        removes it.
         */
        void set_event_filter(event_filter filter);

        /** @brief Installs the handler told of each suspension and resumption, replacing any earlier one. */
        void set_suspend_handler(suspend_handler handler);

        /** @brief Whether the game is suspended now (see @ref suspend_handler). */
        bool is_suspended() const noexcept;

        /**
         * @brief Displays a modal message box parented to the window.
         * @param title    Title of the message box.
         * @param message  Body text of the message box.
         * @param severity Icon / styling of the box; defaults to an error box.
         */
        void show_message(const std::string& title,
                          const std::string& message,
                          message_severity severity = message_severity::error);

        /** @brief Shows the OS cursor. Independent of relative mouse mode. */
        void show_cursor();

        /** @brief Hides the OS cursor. Independent of relative mouse mode. */
        void hide_cursor();

        /**
         * @brief Enables or disables relative mouse mode: the cursor is
         *        locked in place and @ref core::mouse_move reports only
         *        deltas (as for a first-person camera). Visibility of the
         *        cursor is controlled separately by @ref show_cursor /
         *        @ref hide_cursor.
         */
        void set_relative_mouse_mode(bool enabled);

        /**
         * @brief Whether relative mouse mode is currently enabled. In a
         *        browser, which locks the pointer only within a user gesture,
         *        it reads on from the request until the lock comes, and off
         *        once the user leaves the lock (@ref core::pointer_lock_lost).
         */
        bool relative_mouse_mode() const noexcept;

        /**
         * @brief Puts the window in fullscreen (the desktop's mode, no mode
         *        change) or back in a window. A browser enters fullscreen
         *        only within a user gesture: asked for outside one, it enters
         *        at the next click or key. Each change, asked for or the
         *        user's, is reported as @ref core::window_fullscreen.
         */
        void set_fullscreen(bool fullscreen);

        /** @brief Whether the window is fullscreen now. */
        bool is_fullscreen() const noexcept;

        /**
         * @brief Starts or stops OS text input. While enabled the window
         *        emits @ref core::text_input for committed text (and the
         *        platform may show an on-screen keyboard / IME); key events
         *        keep flowing either way. Off by default. In a browser on a
         *        touch device it brings up the on-screen keyboard, whose text
         *        arrives as @ref core::text_input and whose Backspace and
         *        Enter as key presses.
         */
        void set_text_input(bool enabled);

        /**
         * @brief Tells the input method where the text being edited is, in
         *        window coordinates (logical points, as the mouse's): the
         *        field's rect and the caret's offset from its left edge, so
         *        its candidate window opens beside the text.
         */
        void set_text_input_area(float x, float y, float width, float height, float cursor);

        /** @brief Whether text input is currently enabled. */
        bool text_input_active() const noexcept;

        /**
         * @brief Current window size in logical points — the coordinate
         *        space of the mouse events. Zero before @ref init.
         */
        window_extent size() const noexcept;

        /**
         * @brief Current drawable size in pixels — what the swapchain and
         *        render targets must be sized to. Differs from @ref size
         *        by the display scale on high-density displays. Zero
         *        before @ref init.
         */
        window_extent pixel_size() const noexcept;

        /**
         * @brief The display's scale for the window: pixels per point of UI
         *        drawn at the size the display wants (SDL's display scale,
         *        its pixel density times its content scale), 2 on a typical
         *        high-density display; 1 without a window.
         */
        float display_scale() const noexcept;

        /**
         * @brief The pixels of each edge of the drawable outside the safe
         *        area, the part no notch, rounded corner or overscan hides;
         *        none without a window or where the whole window is safe.
         */
        window_insets safe_area() const noexcept;

        /**
         * @brief Whether the window is currently minimized. A minimized
         *        window has no drawable, so the main loop skips rendering
         *        until it is restored.
         */
        bool is_minimized() const noexcept;

        /**
         * @brief The HDR state of the display the window is on, as SDL
         *        reports it (its window HDR properties, whose SDR white level
         *        is in scRGB units of 80 nits). Unknown before @ref init.
         *        @c core::window_hdr_changed announces a change.
         */
        window_hdr_state hdr_state() const noexcept;

        /**
         * @brief Returns the underlying @c SDL_Window pointer.
         *
         * The native handle a GPU surface is created for (see
         * @ref create_vulkan_surface) and what the SDL3 ImGui backend
         * binds to. Ownership stays with the @ref window — callers must
         * not destroy or hold the pointer beyond @ref quit.
         */
        SDL_Window* sdl_window() const noexcept;

        /**
         * @brief The Vulkan instance extensions the window system needs to
         *        present to this window. The strings are owned by SDL and
         *        stay valid until @ref quit. Empty before @ref init, and for a
         *        window not made for Vulkan (@c vulkan_surface).
         */
        std::vector<const char*> vulkan_instance_extensions() const;

        /**
         * @brief The operating system's handle of the window: the @c HWND
         *        on Windows, which a Direct3D 12 swapchain is created for;
         *        null elsewhere and before @ref init.
         */
        void* native_handle() const noexcept;

        /**
         * @brief The window's X11 display connection and window id on Linux, which a WebGPU surface is made for;
         *        null and 0 elsewhere, on another window system and before @ref init.
         */
        void* native_display() const noexcept;

        /** @copydoc native_display */
        uint64_t native_window_id() const noexcept;

        /** @brief The module instance (@c HINSTANCE) of the window on Windows; null elsewhere. */
        void* native_instance() const noexcept;

        /**
         * @brief Creates the Vulkan presentation surface for a window.
         * @param native_window The window's @ref sdl_window.
         * @param instance      The @c VkInstance to create it on.
         * @param surface       Points at the @c VkSurfaceKHR that receives it.
         * @return false, after logging SDL's reason, when it cannot be created.
         */
        static bool create_vulkan_surface(void* native_window, void* instance, void* surface);

        /**
         * @brief Destroys a surface @ref create_vulkan_surface created.
         * @param instance The @c VkInstance it was created on.
         * @param surface  Points at the @c VkSurfaceKHR to destroy.
         */
        static void destroy_vulkan_surface(void* instance, void* surface);

        /**
         * @brief Creates a Metal view over a window made with
         *        @c window_settings::metal_view, which holds the window's
         *        @c CAMetalLayer.
         * @param native_window The window's @ref sdl_window.
         * @return The view (an @c SDL_MetalView), or null, after logging
         *         SDL's reason, when it cannot be created: on a platform
         *         without Metal, always.
         */
        static void* create_metal_view(void* native_window);

        /**
         * @brief The @c CAMetalLayer of a view @ref create_metal_view
         *        created, owned by the view.
         */
        static void* metal_layer(void* view);

        /** @brief Destroys a view @ref create_metal_view created. */
        static void destroy_metal_view(void* view);

    private:
        /** @brief SDL's event watch: follows the events that suspend and resume the game (@ref suspend_handler). */
        static bool watch_suspension(void* self, SDL_Event* event);

        sdl_window_handle m_window;
        gamepad_map m_gamepads;
        event_filter m_event_filter;
        suspend_handler m_suspend_handler;
        suspension_tracker m_suspension;
        bool m_watching_suspension{false};
        pointer_lock_tracker m_pointer_lock;
        bool m_gamepad_subsystem{false};
        bool m_minimized{false};
        bool m_headless{false};
    };
} // namespace platform
