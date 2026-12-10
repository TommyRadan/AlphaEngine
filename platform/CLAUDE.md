# `platform`

This file holds the detail of the `platform` module; the root `CLAUDE.md` has the build and checks, the module map, the dependency rules, the conventions and the workflow every change follows.

Where the engine talks to the OS through SDL3, in namespace `platform`; it depends on `core` only.
(A tool's ImGui overlay, AlphaEditor's, is the one other SDL3 user, through ImGui's own SDL3 backend in `AlphaEngine::imgui`.)

- `platform::window` (`platform/window.hpp`) creates the window,
  as a Vulkan or Metal window or a plain one for a backend that presents to its native handle (`window_settings::vulkan_surface` and `metal_view`, which the engine sets from the GPU backend),
  from `platform::window_settings` (size, fullscreen / borderless mode, resolving a zero size against the display) and pumps the OS event queue once per rendered frame, translating keyboard, mouse, text, window and gamepad events into `core` events on the bus it is handed (`platform/sdl_input.hpp` holds the pure key / button / axis translation),
  with consecutive mouse-motion reports merged into one `mouse_move`.
  A finger is reported as `core::finger_down` / `finger_up` / `finger_motion` in the window's points (`sdl_input::to_window_points`), and the mouse events the OS makes from one say so (`m_from_touch`).
  A key event carries the physical key (from the scancode), which gameplay binds, and the layout's key (from the keycode), for text and UI, plus whether it is an OS repeat;
  `sdl_input::key_display_name` names a physical key under the active layout.
  Every event passes the window's event filter first (`set_event_filter`), which reports the input classes it captures;
  a tool installs it (AlphaEditor does) so a focused ImGui panel keeps its input from the game, though key and mouse-button releases always reach the game so nothing stays held.
  A connected gamepad's event carries its device key (GUID plus serial), by which `core::input` gives a reconnected pad its player back.
  For a headless engine the window brings up SDL's events subsystem alone (`window::init_headless`), with no window or video, so the queue still delivers the quit a signal raises.
  A finger becomes `core::finger_down`, `finger_motion` and `finger_up` in window points, and a mouse event the OS made from a finger says so (`m_from_touch`), so the UI reads each finger once.
  While text input is on (`set_text_input`) it emits the committed text as `core::text_input` and an input method's composition as `core::text_editing`, and `set_text_input_area` tells the input method where the caret is, so its candidates open beside it.
  It watches the events that hide or minimise the window, or send the application to the background (`platform/app_suspension.hpp`'s `suspension_tracker`), as SDL raises them, and tells the engine's `suspend_handler` at once, since a browser runs no frame while its tab is hidden.
  It puts the window in fullscreen and back at run time (`set_fullscreen`, the desktop's mode), reporting each change, the user's too, as `core::window_fullscreen`;
  in a browser, which locks the pointer and enters fullscreen only within a user gesture, SDL defers both requests to the next click or key, a pointer lock the user leaves turns relative mouse mode off and is reported as `core::pointer_lock_lost` (`platform/pointer_lock.hpp`),
  and text input on a touch device raises the on-screen keyboard, a hidden text field whose text and Backspace and Enter reach the engine as `core::text_input` and key presses (`platform/screen_keyboard.hpp`);
  gamepads come through the browser's Gamepad API, which SDL maps, and keep their players by device key as on the desktop.
  It reports the display's scale (`display_scale`, pixels per point of UI) and the drawable's safe area (`safe_area`, the insets no notch or overscan hides), which the runtime lays UI documents out by.
  The window also supplies what the GPU device needs to present — its native handle, a Vulkan surface factory and the instance extensions,
  and a Metal view factory whose view holds the window's `CAMetalLayer` — which the engine hands to the device as a `gpu::surface_desc`.
- `platform/audio_device.hpp` implements `core::audio`'s playback device and WAV decoder over SDL's audio streams (the stream's get callback, on SDL's audio device thread,
  pulls the mix through the render function the mixer hands `open`, at the channel count the mixer asks for, and `device_channels` reports the default device's own, which a mix of more channels is folded into;
  in a browser SDL plays through Web Audio, whose context the page keeps suspended until the first click, key or touch, which the page's listeners resume it from (`cmake/web/shell.html`, with a prompt until then), and `audio_output_unlocked` reads whether it plays;
  with WebAssembly threads the engine's output is instead `platform/web_audio_output.hpp`'s (`make_audio_output` picks it), which pulls the mix on an AudioWorklet's thread (Emscripten's Wasm Audio Worklets, `-sAUDIO_WORKLET`), as SDL's device thread does on the desktop, rather than between frames on the main thread);
- `platform/platform.hpp` provides the executable and per-user preference directories (`base_path`, `pref_path`; in the web build the preference directory lives in IndexedDB, mounted and read by the page before `main` and written back every second, when the page is hidden and when `sync_preferences` asks, after a save game is written and as the engine quits, `cmake/web/preferences.js`), setting an environment variable, and `install_log_sinks`,
  which adds the `engine.log` mirror in the directory it is handed (the engine passes the pref path) and routes SDL's own diagnostics into the log under the `sdl` category;
- `platform/platform.hpp`'s `install_clipboard` backs `core/clipboard.hpp` with SDL's clipboard, which the engine installs once the window is up and removes before it goes;
- `platform/web_content.hpp` (the web build only) reads the game's content archive by range over HTTP, as a `core::byte_source`, through Emscripten's fetch API:
  the ranges the page fetched before `main()` (`cmake/web/content.js`) are served at once, a worker fetches a range synchronously, and the main thread's reads are fetched ahead (`byte_source::fetch`), since it cannot wait;
- `platform/dynamic_library.hpp` loads shared libraries;
- `platform/crash_handler.hpp` installs the crash handler,
  the one part of the module written against the OS's own APIs rather than SDL (`sigaction` on an alternate signal stack and libc's `backtrace` on Linux and macOS;
  `SetUnhandledExceptionFilter`, DbgHelp and `MiniDumpWriteDump` on Windows): on a fatal signal,
  an unhandled structured exception or `std::terminate` it writes a report (reason, time, the details the engine set — version, command line, resolved settings — a stack trace and the last log lines, kept by a log sink of its own) to `<pref path>/crashes/`,
  with a minidump beside it on Windows, and prints its path to stderr.
