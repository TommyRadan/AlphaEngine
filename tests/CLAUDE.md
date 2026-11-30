# `tests`

This file holds the detail of the unit tests; the root `CLAUDE.md` has the build and checks, the module map, the dependency rules, the conventions and the workflow every change follows.

The unit tests build into one executable, `alpha_tests`, on [doctest](https://github.com/doctest/doctest) (fetched by the root `CMakeLists.txt` and pinned by tag). It links `alpha_world`, which brings the other engine libraries with it, and `alpha_app`, for the project files and the public API (`<alpha/...>`), and is left out of the default build like the showcases: `cmake --build build --target alpha_tests && ./Binaries/alpha_tests` builds and runs it. doctest's own options apply: `--test-case="scheduler*"` runs the matching cases, `--success` lists every assertion, `--help` lists the rest. The engine logs at `error` while the tests run, since several of them feed it malformed input on purpose; `ALPHAENGINE_LOG_LEVEL` sets another level the way it does for the engine.

## Layout

- `main.cpp` — the entry point: sets the log level and runs doctest.
- `support/` — what the tests share: `temporary_directory` (a scratch directory removed afterwards), `scoped_environment_variable`, `scoped_log_level` and `read_file`, all in namespace `tests`.
- `core/`, `platform/`, `runtime/`, `assets/`, `rendering_engine/`, `app/` — one `<area>_tests.cpp` per area of the module of the same name (`core/pool_tests.cpp`, `runtime/scheduler_tests.cpp`, ...), listed in `tests/CMakeLists.txt`. `platform/` covers the pure SDL translations of `platform/sdl_input.hpp`, which is why `alpha_tests` also links SDL3, and, outside Windows, the crash handler, whose cases crash a forked child and read the report it leaves.

The target is a module of the include check (`cmake/module_includes.cmake`) like the engine libraries: a test includes engine headers by their path from the source root (`<runtime/scene.hpp>`), its own helpers the same way (`<tests/support/test_support.hpp>`), and nothing from a module `alpha_world` and `alpha_app` do not reach (the editor, a game module). `ALPHAENGINE_SOURCE_DIR` names the repository root, where a test finds the files under `projects/`.

## Reaching engine code without a window or GPU

- **No running engine.** Nothing here initialises a `runtime::engine`, and most tests construct none. A test that updates behaviours, scripted ones included, constructs one without calling `init` — so no window, GPU device or audio device comes up — and brings up only its script host (`scripts->init(*systems, *input, *time)`) and its scenes (`runtime/behavior_tests.cpp`); its clock is never ticked, so every delta is zero. Build the subsystem under test directly: a `core::event_bus`, a `core::input` initialised against that bus, a `runtime::scheduler` over a `core::time`, a `runtime::scene` (with `init` / `quit`), or a `runtime::scene_manager` over a default-constructed `rendering_engine::render_world`, which owns no GPU resource. A `runtime::physics::world` comes up against the test's own bus and job pool (`init(&events, jobs)`) and takes bodies through its `attach` calls with the `rigidbody_state` / `collider_state` a component would own. A scene reaches an engine only through the `runtime::engine_services` its scene manager was given (`scene_manager{world, &services}`): without them a behaviour is updated with zero deltas and the rigidbody, collider and audio components attach without a subsystem, and a test can hand a scene services that point at its own `core::time` and the like. Anything that uploads to the GPU stays out of the tests.
- **Input.** `core::input` reads only the raw input events `platform::window` emits, so a test emits `core::key_down`, `core::gamepad_connected`, ... on the bus itself and calls `begin_step` where the scheduler would.
- **Time.** A `core::time` that is never ticked keeps a zero frame delta; a test puts whole fixed steps in the accumulator with `accumulate` and lets `scheduler::run_frame` drain them. A step length that is a power of two keeps that arithmetic exact.
- **Scenes.** Plain components with `on_fixed_update(node&)` / `on_update(node&)` / `on_destroy()` / `on_active_changed(node&, bool)` hooks observe the scene. A hook changes the tree only through the scene's deferred commands (it may create nodes and add components at once); an immediate structural call from inside a traversal asserts in a Debug build.
- **GPU logic.** What the renderer and the Vulkan backend decide without a device is tested directly: the settings, the `gpu::` descriptor rules, and the backend's device-free decisions in `rendering_engine/gpu/backend/vulkan/vk_negotiate.hpp` (the target links the Vulkan headers, not the loader). Nothing here creates a `gpu::device`.
- **Files.** Anything a test reads or writes goes in a `tests::temporary_directory` and is addressed by absolute path, which the VFS passes through without a mount, so no test changes the process-wide VFS. An environment variable is set through `tests::scoped_environment_variable`.
- **Registered types.** A test file may register its own component types with a `REFLECT_TYPES()` block (the executable compiles it directly, so the static initialiser runs), under a name no engine type uses.

## Conventions

- Test cases are named `"<area>: <behaviour, as a sentence>"`; every other identifier follows the engine's naming (snake_case) and formatting, and the files carry the SPDX lines. clang-format and clang-tidy check `tests/` with the engine directories.
- A test describes the engine's current, intended behaviour and passes; a known bug is fixed (with its test) in its own change rather than captured as a failing or skipped test.
- No test depends on another's state or on the order the cases run in, and none needs the network.
