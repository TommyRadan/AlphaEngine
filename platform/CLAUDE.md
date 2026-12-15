# Platform

`alpha_platform` translates between SDL or native OS services and core interfaces.
The runtime owns the window and supplies its native handles or surface factories to the GPU.
Keep backend selection and rendering out of this module.

## Window and input

Start with [the event pump](window.cpp) and [SDL input translation](sdl_input.hpp).
Translate platform events into core events and keep action bindings in `core::input`.

- Use physical keys for gameplay bindings, layout-aware keys for labels and text events for committed text.
- A tool may capture input through the event filter.
  Forward key and mouse-button releases even when captured so the game cannot retain a held input.
- Keep touch-generated mouse events distinguishable from physical mouse events.
  A finger should activate a widget only once.
- Distinguish window points from drawable pixels on high-DPI displays.
  Handle a zero drawable extent during minimisation.
- Headless mode still needs the SDL event queue for quit requests.

## Platform lifetimes

[Audio output](audio_device.hpp) pulls samples from the core mixer.
The callback must stop before its mixer is destroyed.
The threaded browser build uses a [Web Audio worklet](web_audio_output.hpp).

A browser may stop running frames when a tab becomes hidden.
Report suspension as the event arrives through the [suspension tracker](app_suspension.hpp).
Pointer lock, fullscreen and audio playback can depend on a user gesture.
Keep the [web shell](../cmake/web) and platform events consistent.

## Verification

Exercise translations, suspension and pointer lock in [platform tests](../tests/platform).
Use the [web input game](../tests/consumer/web_input) for interactions that need a browser.
