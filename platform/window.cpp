// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <platform/window.hpp>

#include <algorithm>
#include <array>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

#include <SDL3/SDL.h>
#include <SDL3/SDL_metal.h>
#include <SDL3/SDL_vulkan.h>

#if defined(__EMSCRIPTEN__)
#include <emscripten/em_js.h>
#include <emscripten/html5.h>
#endif

#include <core/event_engine.hpp>
#include <core/log.hpp>
#include <platform/screen_keyboard.hpp>
#include <platform/sdl_input.hpp>
#include <platform/window_settings.hpp>

#if defined(__EMSCRIPTEN__)
// The on-screen keyboard of a touch device, raised by focusing a hidden text
// field: its text, and its Backspace and Enter as \b and \r, gather in
// Module.alphaKeyboardText until the window takes them. The field keeps one
// character so that a Backspace on it still raises an input event, and its
// key events stop at it, so SDL does not read them a second time.
// clang-format off
EM_JS(void, alpha_screen_keyboard, (int show), {
    if (!(navigator.maxTouchPoints > 0) || !matchMedia('(pointer: coarse)').matches)
    {
        return;
    }
    let field = Module['alphaKeyboardField'];
    if (!field)
    {
        field = document.createElement('input');
        field.type = 'text';
        field.autocapitalize = 'off';
        field.autocomplete = 'off';
        field.spellcheck = false;
        field.setAttribute('aria-hidden', 'true');
        field.style.cssText =
            'position:fixed;left:0;bottom:0;width:1px;height:1px;opacity:0;border:0;padding:0;font-size:16px';
        Module['alphaKeyboardText'] = "";
        let key_pushed = false;
        function reset()
        {
            field.value = ' ';
            field.setSelectionRange(1, 1);
        }
        function stop(event)
        {
            event.stopPropagation();
        }
        field.addEventListener('keydown', function(event)
        {
            event.stopPropagation();
            if (event.key === 'Backspace' || event.key === 'Enter')
            {
                Module['alphaKeyboardText'] += event.key === 'Backspace' ? '\b' : '\r';
                key_pushed = true;
                event.preventDefault();
                reset();
            }
        });
        field.addEventListener('keyup', stop);
        field.addEventListener('keypress', stop);
        field.addEventListener('input', function(event)
        {
            if (event.inputType === 'deleteContentBackward')
            {
                if (!key_pushed)
                {
                    Module['alphaKeyboardText'] += '\b';
                }
            }
            else if (event.inputType === 'insertLineBreak')
            {
                Module['alphaKeyboardText'] += '\r';
            }
            else if (event.data)
            {
                Module['alphaKeyboardText'] += event.data;
            }
            key_pushed = false;
            reset();
        });
        document.body.appendChild(field);
        Module['alphaKeyboardField'] = field;
        reset();
    }
    if (show)
    {
        field.focus({preventScroll: true});
    }
    else
    {
        field.blur();
    }
});
// clang-format on

// Copies what the on-screen keyboard gathered into @p out, as UTF-8 of fewer than @p capacity bytes, keeping
// what does not fit for the next call; returns the bytes written.
EM_JS(int, alpha_take_screen_keyboard_text, (char* out, int capacity), {
    const text = Module['alphaKeyboardText'] || "";
    if (!text)
    {
        return 0;
    }
    const encoder = new TextEncoder();
    let taken = "";
    let size = 0;
    for (const character of text)
    {
        const length = encoder.encode(character).length;
        if (size + length >= capacity)
        {
            break;
        }
        taken += character;
        size += length;
    }
    Module['alphaKeyboardText'] = text.slice(taken.length);
    HEAPU8.set(encoder.encode(taken), out);
    return size;
});

// Emscripten holds a request for fullscreen or the pointer lock made outside a user gesture until the next one, and
// then always enters fullscreen first: JSEvents.deferCall (its libhtml5.js) sorts the held requests by precedence, 1
// for fullscreen and 2 for the lock. Entering fullscreen uses the gesture up, so the browser refuses the lock, and a
// game in a fullscreen window never gets it from the first click. The lock uses nothing up, so this puts a held
// request for it first.
// clang-format off
EM_JS_DEPS(alpha_lock_pointer_before_fullscreen, "$JSEvents,$requestPointerLock");
EM_JS(void, alpha_lock_pointer_before_fullscreen, (), {
    for (const call of JSEvents.deferredCalls)
    {
        if (call.targetFunction === requestPointerLock)
        {
            call.precedence = 0;
        }
    }
    JSEvents.deferredCalls.sort((a, b) => a.precedence - b.precedence);
});
// clang-format on
#endif

namespace platform
{
    namespace
    {
        SDL_MessageBoxFlags to_message_box_flags(message_severity severity) noexcept
        {
            switch (severity)
            {
            case message_severity::information:
                return SDL_MESSAGEBOX_INFORMATION;
            case message_severity::warning:
                return SDL_MESSAGEBOX_WARNING;
            case message_severity::error:
                break;
            }
            return SDL_MESSAGEBOX_ERROR;
        }

        // SDL reports sizes as signed ints; the engine's extents are unsigned.
        std::uint32_t to_extent(int value) noexcept
        {
            return static_cast<std::uint32_t>(std::max(value, 0));
        }

        // The window-family and gamepad-family dispatchers live here rather
        // than as members so the header need not name SDL_Event; they get the
        // window state they touch handed in.
        void dispatch_window_event(const SDL_Event& event, core::event_bus& bus, const window& self, bool& minimized);
        void dispatch_gamepad_event(const SDL_Event& event, core::event_bus& bus, gamepad_map& gamepads);
        std::string gamepad_device_key(SDL_Gamepad* gamepad);
    } // namespace

    void sdl_window_deleter::operator()(SDL_Window* w) const noexcept
    {
        if (w != nullptr)
        {
            SDL_DestroyWindow(w);
        }
    }

    void sdl_gamepad_deleter::operator()(SDL_Gamepad* gamepad) const noexcept
    {
        if (gamepad != nullptr)
        {
            SDL_CloseGamepad(gamepad);
        }
    }

    window::window() = default;

    void window::init(window_settings& settings)
    {
        LOG_INF("Init platform::window");

        if (!SDL_InitSubSystem(SDL_INIT_VIDEO))
        {
            LOG_FTL("Could not initialize video system");
            LOG_FTL("SDL_Error: %s", SDL_GetError());
            throw std::runtime_error{"Could not initialize video system"};
        }

        // Gamepads are optional: a platform without joystick support still
        // gets a window and keyboard / mouse input, it just never sees a
        // gamepad_* event.
        m_gamepad_subsystem = SDL_InitSubSystem(SDL_INIT_GAMEPAD);
        if (!m_gamepad_subsystem)
        {
            LOG_WRN("Could not initialize gamepad subsystem: %s", SDL_GetError());
        }

        // A zero width or height means "match the primary display" (the
        // release default). The display can only be queried now that the
        // video subsystem is up; the concrete size is written back to the
        // settings so the swapchain, the projection and the debug inspector
        // all read it.
        if (settings.uses_native_resolution())
        {
            const SDL_DisplayMode* display_mode = SDL_GetCurrentDisplayMode(SDL_GetPrimaryDisplay());
            if (display_mode != nullptr && display_mode->w > 0 && display_mode->h > 0)
            {
                if (settings.width == 0)
                {
                    settings.width = to_extent(display_mode->w);
                }
                if (settings.height == 0)
                {
                    settings.height = to_extent(display_mode->h);
                }
                LOG_INF("Display mode %dx%d; window size resolved to %ux%u",
                        display_mode->w,
                        display_mode->h,
                        settings.width,
                        settings.height);
            }
            else
            {
                if (settings.width == 0)
                {
                    settings.width = 1280;
                }
                if (settings.height == 0)
                {
                    settings.height = 720;
                }
                settings.mode = window_mode::windowed;
                LOG_WRN("SDL_GetCurrentDisplayMode failed (%s); falling back to %ux%u windowed",
                        SDL_GetError(),
                        settings.width,
                        settings.height);
            }
        }
        // The GPU device owns presentation: Vulkan through
        // vkQueuePresentKHR, for which the window is an SDL_WINDOW_VULKAN
        // container, Metal through the CAMetalLayer of an SDL_WINDOW_METAL
        // window's Metal view (metal_view); a backend that presents to the
        // native handle (native_handle) needs no flag at all.
        SDL_WindowFlags window_flags{settings.metal_view       ? SDL_WINDOW_METAL
                                     : settings.vulkan_surface ? SDL_WINDOW_VULKAN
                                                               : SDL_WindowFlags{0}};
        // Resizable so the user (and the window manager) can change the size,
        // reported through window_resized; high-pixel-density so the drawable
        // matches the display's native pixel grid instead of a scaled logical
        // size — pixel_size() is what the swapchain follows.
        window_flags |= SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY;
        const window_mode mode{settings.mode};

        bool fullscreen = false;
        if (mode == window_mode::borderless)
        {
            window_flags |= SDL_WINDOW_BORDERLESS;
        }

        if (mode == window_mode::fullscreen)
        {
            window_flags |= SDL_WINDOW_FULLSCREEN;
            fullscreen = true;
        }

        LOG_INF("Creating window: title='%s' size=%ux%u mode=%s",
                settings.title.c_str(),
                settings.width,
                settings.height,
                window_mode_name(mode));

        m_window.reset(SDL_CreateWindow(settings.title.c_str(), settings.width, settings.height, window_flags));

        if (m_window == nullptr)
        {
            LOG_FTL("Cannot create window");
            LOG_FTL("SDL Error: %s", SDL_GetError());
            throw std::runtime_error{SDL_GetError()};
        }

        const window_extent pixels = pixel_size();
        LOG_INF("Window drawable: %ux%u pixels", pixels.width, pixels.height);

        if (fullscreen)
        {
            hide_cursor();
            set_relative_mouse_mode(true);
        }

        LOG_INF("SDL window created (%s presentation)",
                settings.metal_view ? "Metal" : (settings.vulkan_surface ? "Vulkan" : "native"));

        // Watched as SDL raises them, not as tick polls them: a browser runs
        // no frame while its tab is hidden, so the handler hears of it at once.
        m_suspension = suspension_tracker{};
        m_watching_suspension = SDL_AddEventWatch(&window::watch_suspension, this);
    }

    bool window::watch_suspension(void* self, SDL_Event* event)
    {
        auto* const owner = static_cast<window*>(self);
        const std::optional<bool> changed = owner->m_suspension.on_event(event->type);
        if (changed && owner->m_suspend_handler)
        {
            owner->m_suspend_handler(*changed);
        }
        return true;
    }

    void window::set_suspend_handler(suspend_handler handler)
    {
        m_suspend_handler = std::move(handler);
    }

    bool window::is_suspended() const noexcept
    {
        return m_suspension.suspended();
    }

    void window::init_headless()
    {
        LOG_INF("Init platform::window (headless)");
        if (!SDL_InitSubSystem(SDL_INIT_EVENTS))
        {
            LOG_FTL("Could not initialize the events subsystem: %s", SDL_GetError());
            throw std::runtime_error{"Could not initialize the events subsystem"};
        }
        m_headless = true;
    }

    void window::quit()
    {
        if (m_headless)
        {
            SDL_QuitSubSystem(SDL_INIT_EVENTS);
            m_headless = false;
            LOG_INF("Quit platform::window (headless)");
            return;
        }

        if (m_watching_suspension)
        {
            SDL_RemoveEventWatch(&window::watch_suspension, this);
            m_watching_suspension = false;
        }
        // Close the gamepads before the subsystem that owns them goes.
        m_gamepads.clear();
        m_window.reset();

        if (m_gamepad_subsystem)
        {
            SDL_QuitSubSystem(SDL_INIT_GAMEPAD);
            m_gamepad_subsystem = false;
        }
        SDL_QuitSubSystem(SDL_INIT_VIDEO);

        LOG_INF("Quit platform::window");
    }

    window_hdr_state window::hdr_state() const noexcept
    {
        window_hdr_state state;
        const SDL_PropertiesID properties = m_window ? SDL_GetWindowProperties(m_window.get()) : 0;
        if (properties == 0)
        {
            return state;
        }
        // SDL's SDR white level is the value of SDR white in linear sRGB
        // (scRGB), where 1.0 is 80 nits.
        constexpr float scrgb_unit_nits = 80.0f;
        state.enabled = SDL_GetBooleanProperty(properties, SDL_PROP_WINDOW_HDR_ENABLED_BOOLEAN, false);
        state.sdr_white_nits =
            scrgb_unit_nits * SDL_GetFloatProperty(properties, SDL_PROP_WINDOW_SDR_WHITE_LEVEL_FLOAT, 0.0f);
        state.headroom = SDL_GetFloatProperty(properties, SDL_PROP_WINDOW_HDR_HEADROOM_FLOAT, 0.0f);
        return state;
    }

    SDL_Window* window::sdl_window() const noexcept
    {
        return m_window.get();
    }

    std::vector<const char*> window::vulkan_instance_extensions() const
    {
        std::vector<const char*> extensions;
        // SDL answers for a window made for Vulkan alone: elsewhere its video driver may have no Vulkan to ask, as a
        // browser's has not, and SDL calls into it unchecked.
        if (m_window == nullptr || (SDL_GetWindowFlags(m_window.get()) & SDL_WINDOW_VULKAN) == 0)
        {
            return extensions;
        }
        Uint32 count = 0;
        const char* const* names = SDL_Vulkan_GetInstanceExtensions(&count);
        if (names != nullptr)
        {
            extensions.assign(names, names + count);
        }
        return extensions;
    }

    void* window::native_handle() const noexcept
    {
        if (m_window == nullptr)
        {
            return nullptr;
        }
#if defined(_WIN32)
        return SDL_GetPointerProperty(
            SDL_GetWindowProperties(m_window.get()), SDL_PROP_WINDOW_WIN32_HWND_POINTER, nullptr);
#else
        return nullptr;
#endif
    }

    void* window::native_display() const noexcept
    {
        if (m_window == nullptr)
        {
            return nullptr;
        }
        return SDL_GetPointerProperty(
            SDL_GetWindowProperties(m_window.get()), SDL_PROP_WINDOW_X11_DISPLAY_POINTER, nullptr);
    }

    uint64_t window::native_window_id() const noexcept
    {
        if (m_window == nullptr)
        {
            return 0;
        }
        return static_cast<uint64_t>(
            SDL_GetNumberProperty(SDL_GetWindowProperties(m_window.get()), SDL_PROP_WINDOW_X11_WINDOW_NUMBER, 0));
    }

    void* window::native_instance() const noexcept
    {
        if (m_window == nullptr)
        {
            return nullptr;
        }
        return SDL_GetPointerProperty(
            SDL_GetWindowProperties(m_window.get()), SDL_PROP_WINDOW_WIN32_INSTANCE_POINTER, nullptr);
    }

    bool window::create_vulkan_surface(void* native_window, void* instance, void* surface)
    {
        if (!SDL_Vulkan_CreateSurface(static_cast<SDL_Window*>(native_window),
                                      static_cast<VkInstance>(instance),
                                      nullptr,
                                      static_cast<VkSurfaceKHR*>(surface)))
        {
            LOG_FTL("SDL_Vulkan_CreateSurface failed: %s", SDL_GetError());
            return false;
        }
        return true;
    }

    void window::destroy_vulkan_surface(void* instance, void* surface)
    {
        SDL_Vulkan_DestroySurface(static_cast<VkInstance>(instance), *static_cast<VkSurfaceKHR*>(surface), nullptr);
    }

    void* window::create_metal_view(void* native_window)
    {
        SDL_MetalView view = SDL_Metal_CreateView(static_cast<SDL_Window*>(native_window));
        if (view == nullptr)
        {
            LOG_FTL("SDL_Metal_CreateView failed: %s", SDL_GetError());
        }
        return view;
    }

    void* window::metal_layer(void* view)
    {
        return SDL_Metal_GetLayer(static_cast<SDL_MetalView>(view));
    }

    void window::destroy_metal_view(void* view)
    {
        SDL_Metal_DestroyView(static_cast<SDL_MetalView>(view));
    }

    void window::set_event_filter(event_filter filter)
    {
        m_event_filter = std::move(filter);
    }

    void window::show_message(const std::string& title, const std::string& message, message_severity severity)
    {
        SDL_ShowSimpleMessageBox(to_message_box_flags(severity), title.c_str(), message.c_str(), m_window.get());
    }

    void window::show_cursor()
    {
        SDL_ShowCursor();
    }

    void window::hide_cursor()
    {
        SDL_HideCursor();
    }

    void window::set_relative_mouse_mode(bool enabled)
    {
        if (m_window == nullptr)
        {
            return;
        }
        if (!SDL_SetWindowRelativeMouseMode(m_window.get(), enabled))
        {
            LOG_WRN("Could not %s relative mouse mode: %s", enabled ? "enable" : "disable", SDL_GetError());
        }
#if defined(__EMSCRIPTEN__)
        alpha_lock_pointer_before_fullscreen();
#endif
    }

    bool window::relative_mouse_mode() const noexcept
    {
        return m_window != nullptr && SDL_GetWindowRelativeMouseMode(m_window.get());
    }

    void window::set_fullscreen(bool fullscreen)
    {
        if (m_window == nullptr)
        {
            return;
        }
        // The desktop's mode: no display mode is set, so leaving restores the window as it was.
        if (!SDL_SetWindowFullscreenMode(m_window.get(), nullptr) ||
            !SDL_SetWindowFullscreen(m_window.get(), fullscreen))
        {
            LOG_WRN("Could not %s fullscreen: %s", fullscreen ? "enter" : "leave", SDL_GetError());
        }
    }

    bool window::is_fullscreen() const noexcept
    {
        return m_window != nullptr && (SDL_GetWindowFlags(m_window.get()) & SDL_WINDOW_FULLSCREEN) != 0;
    }

    void window::set_text_input_area(float x, float y, float width, float height, float cursor)
    {
        if (m_window == nullptr)
        {
            return;
        }
        const SDL_Rect area{
            static_cast<int>(x), static_cast<int>(y), static_cast<int>(width), static_cast<int>(height)};
        if (!SDL_SetTextInputArea(m_window.get(), &area, static_cast<int>(cursor)))
        {
            LOG_DBG("Could not place the text input area: %s", SDL_GetError());
        }
    }

    void window::set_text_input(bool enabled)
    {
        if (m_window == nullptr)
        {
            return;
        }
#if defined(__EMSCRIPTEN__)
        alpha_screen_keyboard(enabled ? 1 : 0);
#endif
        const bool ok = enabled ? SDL_StartTextInput(m_window.get()) : SDL_StopTextInput(m_window.get());
        if (!ok)
        {
            LOG_WRN("Could not %s text input: %s", enabled ? "start" : "stop", SDL_GetError());
        }
    }

    bool window::text_input_active() const noexcept
    {
        return m_window != nullptr && SDL_TextInputActive(m_window.get());
    }

    window_extent window::size() const noexcept
    {
        window_extent extent{};
        int width = 0;
        int height = 0;
        if (m_window != nullptr && SDL_GetWindowSize(m_window.get(), &width, &height))
        {
            extent.width = to_extent(width);
            extent.height = to_extent(height);
        }
        return extent;
    }

    window_extent window::pixel_size() const noexcept
    {
        window_extent extent{};
        int width = 0;
        int height = 0;
        if (m_window != nullptr && SDL_GetWindowSizeInPixels(m_window.get(), &width, &height))
        {
            extent.width = to_extent(width);
            extent.height = to_extent(height);
        }
        return extent;
    }

    float window::display_scale() const noexcept
    {
        if (m_window == nullptr)
        {
            return 1.0f;
        }
        const float scale = SDL_GetWindowDisplayScale(m_window.get());
        return scale > 0.0f ? scale : 1.0f;
    }

    window_insets window::safe_area() const noexcept
    {
        window_insets insets{};
        SDL_Rect safe{};
        int width = 0;
        int height = 0;
        if (m_window == nullptr || !SDL_GetWindowSafeArea(m_window.get(), &safe) ||
            !SDL_GetWindowSize(m_window.get(), &width, &height))
        {
            return insets;
        }
        // The safe area is in window coordinates; the drawable's pixels are as many more as its density says.
        const float density =
            SDL_GetWindowPixelDensity(m_window.get()) > 0.0f ? SDL_GetWindowPixelDensity(m_window.get()) : 1.0f;
        insets.left = static_cast<float>(safe.x) * density;
        insets.top = static_cast<float>(safe.y) * density;
        insets.right = static_cast<float>(width - safe.x - safe.w) * density;
        insets.bottom = static_cast<float>(height - safe.y - safe.h) * density;
        return insets;
    }

    bool window::is_minimized() const noexcept
    {
        return m_minimized;
    }

    void window::tick(core::event_bus& bus)
    {
        SDL_Event event{};

        // Consecutive motion events are merged into one mouse_move: their
        // deltas summed, the last position kept. A high-polling-rate mouse
        // reports hundreds of them per frame, and every listener only
        // accumulates them. Any other event emits the merged motion first,
        // so motion and clicks still reach the bus in the order they
        // happened.
        std::optional<core::mouse_move> motion;
        const auto emit_motion = [&bus, &motion]
        {
            if (motion.has_value())
            {
                bus.emit<core::mouse_move>(*motion);
                motion.reset();
            }
        };

        SDL_PumpEvents();
        while (SDL_PollEvent(&event))
        {
            // The filter sees every event first. While it captures an input
            // class (a focused debug panel, say), the same click / keystroke
            // does not also drive the camera or game modules.
            const input_capture capture = m_event_filter ? m_event_filter(&event) : input_capture{};

            if (event.type != SDL_EVENT_MOUSE_MOTION)
            {
                emit_motion();
            }

            switch (event.type)
            {
            case SDL_EVENT_KEY_DOWN:
            case SDL_EVENT_KEY_UP:
            {
                // A release always reaches the game, even while the filter
                // captures the keyboard: a key held while an editor panel
                // takes focus would otherwise stay down in core::input.
                const bool is_down = event.type == SDL_EVENT_KEY_DOWN;
                if (capture.keyboard && is_down)
                {
                    break;
                }
                // The key code follows the physical position (the scancode),
                // so gameplay bindings stay put under any layout; the layout
                // key code follows the keycode, for text and UI. Keys the
                // engine has no name for arrive as key_code::unknown rather
                // than as a raw value cast into the enum.
                const core::key_code code = sdl_input::scancode_to_key_code(event.key.scancode);
                const core::key_code layout_code = sdl_input::keycode_to_key_code(event.key.key);
                if (is_down)
                {
                    core::key_down key_down{};
                    key_down.m_key_code = code;
                    key_down.m_layout_key_code = layout_code;
                    key_down.m_repeat = event.key.repeat;
                    bus.emit<core::key_down>(key_down);
                }
                else
                {
                    core::key_up key_up{};
                    key_up.m_key_code = code;
                    key_up.m_layout_key_code = layout_code;
                    bus.emit<core::key_up>(key_up);
                }
                break;
            }

            case SDL_EVENT_MOUSE_BUTTON_DOWN:
            case SDL_EVENT_MOUSE_BUTTON_UP:
            {
                // As with keys, a release is forwarded even while the mouse
                // is captured, so a button let go over an editor panel does
                // not stay down.
                if (capture.mouse && event.type == SDL_EVENT_MOUSE_BUTTON_DOWN)
                {
                    break;
                }
                // A button without an engine name is dropped outright: there
                // is no honest code to emit for it, and a guessed one (a
                // spurious left-button release, say) would cancel whatever
                // the real left button is doing.
                const std::optional<core::mouse_key_code> code = sdl_input::to_mouse_key_code(event.button.button);
                if (!code.has_value())
                {
                    break;
                }
                if (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN)
                {
                    core::mouse_key_down mouse_key_down{};
                    mouse_key_down.m_key_code = *code;
                    mouse_key_down.m_x = event.button.x;
                    mouse_key_down.m_y = event.button.y;
                    mouse_key_down.m_from_touch = event.button.which == SDL_TOUCH_MOUSEID;
                    bus.emit<core::mouse_key_down>(mouse_key_down);
                }
                else
                {
                    core::mouse_key_up mouse_key_up{};
                    mouse_key_up.m_key_code = *code;
                    mouse_key_up.m_x = event.button.x;
                    mouse_key_up.m_y = event.button.y;
                    mouse_key_up.m_from_touch = event.button.which == SDL_TOUCH_MOUSEID;
                    bus.emit<core::mouse_key_up>(mouse_key_up);
                }
                break;
            }

            case SDL_EVENT_MOUSE_MOTION:
            {
                if (capture.mouse)
                {
                    break;
                }
                // SDL3 reports motion as floats; keep the fraction so slow
                // drags on high-polling-rate or scaled mice are not
                // truncated to zero.
                if (!motion.has_value())
                {
                    motion = core::mouse_move{};
                }
                motion->m_delta_x += event.motion.xrel;
                motion->m_delta_y += event.motion.yrel;
                motion->m_x = event.motion.x;
                motion->m_y = event.motion.y;
                motion->m_from_touch = event.motion.which == SDL_TOUCH_MOUSEID;
                break;
            }

            case SDL_EVENT_MOUSE_WHEEL:
            {
                if (capture.mouse)
                {
                    break;
                }
                core::mouse_wheel mouse_wheel{};
                mouse_wheel.m_delta_x = event.wheel.x;
                mouse_wheel.m_delta_y = event.wheel.y;
                mouse_wheel.m_x = event.wheel.mouse_x;
                mouse_wheel.m_y = event.wheel.mouse_y;
                bus.emit<core::mouse_wheel>(mouse_wheel);
                break;
            }

            case SDL_EVENT_FINGER_DOWN:
            case SDL_EVENT_FINGER_UP:
            case SDL_EVENT_FINGER_MOTION:
            {
                if (capture.mouse && event.type == SDL_EVENT_FINGER_DOWN)
                {
                    break;
                }
                int width = 0;
                int height = 0;
                SDL_GetWindowSize(m_window.get(), &width, &height);
                const sdl_input::finger_points finger = sdl_input::to_window_points(event.tfinger, width, height);
                if (event.type == SDL_EVENT_FINGER_DOWN)
                {
                    bus.emit<core::finger_down>(core::finger_down{finger.finger, finger.x, finger.y});
                }
                else if (event.type == SDL_EVENT_FINGER_UP)
                {
                    bus.emit<core::finger_up>(core::finger_up{finger.finger, finger.x, finger.y});
                }
                else
                {
                    bus.emit<core::finger_motion>(
                        core::finger_motion{finger.finger, finger.x, finger.y, finger.delta_x, finger.delta_y});
                }
                break;
            }

            case SDL_EVENT_TEXT_INPUT:
            {
                if (capture.keyboard || event.text.text == nullptr)
                {
                    break;
                }
                core::text_input text_input{};
                text_input.m_text = event.text.text;
                bus.emit<core::text_input>(std::move(text_input));
                break;
            }

            case SDL_EVENT_TEXT_EDITING:
            {
                if (capture.keyboard)
                {
                    break;
                }
                core::text_editing editing{};
                editing.m_text = event.edit.text != nullptr ? event.edit.text : "";
                editing.m_start = event.edit.start;
                editing.m_length = event.edit.length;
                bus.emit<core::text_editing>(std::move(editing));
                break;
            }

            case SDL_EVENT_GAMEPAD_ADDED:
            case SDL_EVENT_GAMEPAD_REMOVED:
            case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
            case SDL_EVENT_GAMEPAD_BUTTON_UP:
            case SDL_EVENT_GAMEPAD_AXIS_MOTION:
                dispatch_gamepad_event(event, bus, m_gamepads);
                break;

            case SDL_EVENT_QUIT:
                bus.emit<core::quit_requested>();
                break;

            default:
                if (event.type >= SDL_EVENT_WINDOW_FIRST && event.type <= SDL_EVENT_WINDOW_LAST)
                {
                    dispatch_window_event(event, bus, *this, m_minimized);
                }
                break;
            }
        }
        emit_motion();

#if defined(__EMSCRIPTEN__)
        if (m_window != nullptr)
        {
            // A browser reports no event when the user leaves the pointer lock; SDL would take it again at the
            // next click, so relative mouse mode is turned off and the game told instead.
            EmscriptenPointerlockChangeEvent lock{};
            const bool locked =
                emscripten_get_pointerlock_status(&lock) == EMSCRIPTEN_RESULT_SUCCESS && lock.isActive != 0;
            if (m_pointer_lock.update(relative_mouse_mode(), locked))
            {
                LOG_INF("The pointer lock was left; relative mouse mode is off");
                set_relative_mouse_mode(false);
                bus.emit<core::pointer_lock_lost>();
            }

            std::array<char, 1024> typed{};
            const int length = alpha_take_screen_keyboard_text(typed.data(), static_cast<int>(typed.size()));
            emit_screen_keyboard_text(std::string_view{typed.data(), static_cast<std::size_t>(std::max(length, 0))},
                                      bus);
        }
#endif
    }

    namespace
    {
        void dispatch_window_event(const SDL_Event& event, core::event_bus& bus, const window& self, bool& minimized)
        {
            switch (event.type)
            {
            case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
            {
                // The drawable changed: a user resize, a DPI-scale change or a
                // move onto a display with another scale. SDL_EVENT_WINDOW_RESIZED
                // only covers the logical size, so this is the event the
                // swapchain follows; the logical size is read alongside it.
                const window_extent logical = self.size();
                core::window_resized resized{};
                resized.m_width = logical.width;
                resized.m_height = logical.height;
                resized.m_pixel_width = to_extent(event.window.data1);
                resized.m_pixel_height = to_extent(event.window.data2);
                bus.emit<core::window_resized>(resized);
                break;
            }

            case SDL_EVENT_WINDOW_MINIMIZED:
                if (!minimized)
                {
                    minimized = true;
                    core::window_minimized changed{};
                    changed.m_minimized = true;
                    bus.emit<core::window_minimized>(changed);
                }
                break;

            case SDL_EVENT_WINDOW_RESTORED:
            case SDL_EVENT_WINDOW_MAXIMIZED:
                // Maximizing a minimized window skips the restored event.
                if (minimized)
                {
                    minimized = false;
                    core::window_minimized changed{};
                    changed.m_minimized = false;
                    bus.emit<core::window_minimized>(changed);
                }
                break;

            case SDL_EVENT_WINDOW_FOCUS_GAINED:
            case SDL_EVENT_WINDOW_FOCUS_LOST:
            {
                core::window_focus focus{};
                focus.m_gained = event.type == SDL_EVENT_WINDOW_FOCUS_GAINED;
                bus.emit<core::window_focus>(focus);
                break;
            }

            case SDL_EVENT_WINDOW_ENTER_FULLSCREEN:
            case SDL_EVENT_WINDOW_LEAVE_FULLSCREEN:
                bus.emit<core::window_fullscreen>(
                    core::window_fullscreen{event.type == SDL_EVENT_WINDOW_ENTER_FULLSCREEN});
                break;

            case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
                bus.emit<core::window_close_requested>();
                break;

            case SDL_EVENT_WINDOW_HDR_STATE_CHANGED:
            case SDL_EVENT_WINDOW_DISPLAY_CHANGED:
                bus.emit<core::window_hdr_changed>();
                break;

            default:
                break;
            }
        }

        // The identity core::input remembers a gamepad's player by across a reconnect, where SDL hands out a
        // new instance id: the device GUID (vendor, product, version, bus), plus the serial number when the
        // device reports one, which tells two pads of the same model apart.
        std::string gamepad_device_key(SDL_Gamepad* gamepad)
        {
            SDL_Joystick* joystick = SDL_GetGamepadJoystick(gamepad);
            if (joystick == nullptr)
            {
                return {};
            }
            std::array<char, 33> guid{};
            SDL_GUIDToString(SDL_GetJoystickGUID(joystick), guid.data(), static_cast<int>(guid.size()));
            std::string key{guid.data()};
            const char* serial = SDL_GetGamepadSerial(gamepad);
            if (serial != nullptr && *serial != '\0')
            {
                key += '/';
                key += serial;
            }
            return key;
        }

        void dispatch_gamepad_event(const SDL_Event& event, core::event_bus& bus, gamepad_map& gamepads)
        {
            switch (event.type)
            {
            case SDL_EVENT_GAMEPAD_ADDED:
            {
                // SDL only delivers button / axis events for gamepads that were
                // opened, so open each one as it appears (including the ones
                // already plugged in at init, which SDL announces the same way).
                const SDL_JoystickID id = event.gdevice.which;
                sdl_gamepad_handle gamepad{SDL_OpenGamepad(id)};
                if (gamepad == nullptr)
                {
                    LOG_WRN("Could not open gamepad %u: %s", id, SDL_GetError());
                    break;
                }
                const char* name = SDL_GetGamepadName(gamepad.get());
                LOG_INF("Gamepad connected: id=%u name='%s'", id, name != nullptr ? name : "unknown");
                core::gamepad_connected connected{};
                connected.m_id = id;
                connected.m_device_key = gamepad_device_key(gamepad.get());
                switch (SDL_GetGamepadType(gamepad.get()))
                {
                case SDL_GAMEPAD_TYPE_XBOX360:
                case SDL_GAMEPAD_TYPE_XBOXONE:
                    connected.m_family = core::gamepad_family::xbox;
                    break;
                case SDL_GAMEPAD_TYPE_PS3:
                case SDL_GAMEPAD_TYPE_PS4:
                case SDL_GAMEPAD_TYPE_PS5:
                    connected.m_family = core::gamepad_family::playstation;
                    break;
                case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_PRO:
                case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_LEFT:
                case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_RIGHT:
                case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_PAIR:
                    connected.m_family = core::gamepad_family::nintendo;
                    break;
                default:
                    break;
                }
                gamepads[id] = std::move(gamepad);
                bus.emit<core::gamepad_connected>(connected);
                break;
            }

            case SDL_EVENT_GAMEPAD_REMOVED:
            {
                const SDL_JoystickID id = event.gdevice.which;
                // Only gamepads that were opened (and announced) are reported
                // as disconnected.
                if (gamepads.erase(id) == 0)
                {
                    break;
                }
                LOG_INF("Gamepad disconnected: id=%u", id);
                core::gamepad_disconnected disconnected{};
                disconnected.m_id = id;
                bus.emit<core::gamepad_disconnected>(disconnected);
                break;
            }

            case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
            case SDL_EVENT_GAMEPAD_BUTTON_UP:
            {
                core::gamepad_button button{};
                button.m_id = event.gbutton.which;
                button.m_button =
                    sdl_input::to_gamepad_button_code(static_cast<SDL_GamepadButton>(event.gbutton.button));
                button.m_pressed = event.gbutton.down;
                bus.emit<core::gamepad_button>(button);
                break;
            }

            case SDL_EVENT_GAMEPAD_AXIS_MOTION:
            {
                core::gamepad_axis axis{};
                axis.m_id = event.gaxis.which;
                axis.m_axis = sdl_input::to_gamepad_axis_code(static_cast<SDL_GamepadAxis>(event.gaxis.axis));
                axis.m_value = sdl_input::normalize_axis(event.gaxis.value);
                bus.emit<core::gamepad_axis>(axis);
                break;
            }

            default:
                break;
            }
        }
    } // namespace
} // namespace platform
