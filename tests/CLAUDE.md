# `tests`

This file holds the detail of the unit tests; the root `CLAUDE.md` has the build and checks, the module map, the dependency rules, the conventions and the workflow every change follows.

The unit tests build into one executable, `alpha_tests`, on [doctest](https://github.com/doctest/doctest) (fetched by the root `CMakeLists.txt` and pinned by tag).
It links `alpha_world`, which brings the other engine libraries with it, and `alpha_app`, for the project files and the public API (`<alpha/...>`),
and is left out of the default build: `cmake --build build --target alpha_tests && ./Binaries/alpha_tests` builds and runs it. doctest's own options apply: `--test-case="scheduler*"` runs the matching cases,
`--success` lists every assertion, `--help` lists the rest.
The engine logs at `error` while the tests run, since several of them feed it malformed input on purpose; `ALPHAENGINE_LOG_LEVEL` sets another level the way it does for the engine.

## Layout

- `main.cpp` — the entry point: sets the log level and runs doctest.
  Its listener writes each case's name and place to stderr as the case starts when `ALPHAENGINE_TESTS_TRACE_CASES` is set, as CI's unit test steps set it,
  so the last such line of a run that hangs names the case it hangs in.
  A watchdog in the same listener ends the run, with status 124 and the case's name,
  when one case runs longer than `ALPHAENGINE_TESTS_CASE_TIMEOUT` seconds (default 180, `0` for no limit), so a deadlock fails the run in minutes with or without the trace;
  a case that waits on another thread bounds its own wait as well and fails with a message (`tests/core/async_io_tests.cpp`).
- `support/` — what the tests share: `temporary_directory` (a scratch directory removed afterwards), `scoped_environment_variable`,
  `scoped_log_level` and `read_file`, all in namespace `tests`.
- `consumer/` — not a unit test:
  - two minimal games that add the engine with `add_subdirectory()` and define their executables with `alpha_add_game()`,
    `lua_game/` (a scene and Lua scripts, no native code, with a label drawn in the engine's built-in font and a downloadable chunk, `bonus`, whose script it runs when the chunk is mounted) and `native_game/` (a game module in C++), each with its `project.json` and `content/`;
  - `plugins/consumer_greeter/`, a minimal plugin (`cmake/plugins.cmake`) outside any game's directory,
    which the native game names in its `PLUGINS` and finds through `ALPHAENGINE_PLUGIN_PATH`: a game module that loads a scene from the plugin's content (`consumer_greeter:/`) and logs the message of the plugin's settings section,
    which the native game's project sets, and a game module library of the plugin's;
  - `module_game/`, the native game's module built as a game module library (`alpha_add_game_module()`) and a runner with no game code of its own whose project names it,
    loaded with the shared engine and linked in with the static engine from the same sources,
    with the shared engine a second build of the library (`next/`) that `scripts/check_module_reload.sh` swaps in while the runner of a tools build runs, which CI's `consumer` job builds,
    runs for a few frames and packages on every platform;
  - in the web build alone, `web_input/`, a scene whose script logs each browser event it hears, which `scripts/run_web_game.mjs --input web_input/input.json` drives in headless Chromium (a click, a key, a touch, the pointer lock left, the tab hidden and shown) and checks the log of;
  - in a tools configuration against the static or the shared engine, `tool/`, a minimal tool on the engine's tools contract (`AlphaEngine::tools`, `AlphaEngine::imgui`; see `cmake/AlphaEngineGame.cmake`): a `runtime::tool` in a library that draws an ImGui window over every frame through `AlphaEngine::imgui`'s SDL3 platform backend and the GPU device's overlay renderer, handed the tool's context, its executable (`alpha_add_game(... NO_MAIN)`),
    written beside the Lua game's as an editor is beside its game,
    so the two share the run-time files `alpha_add_game()` copies there, on the Lua game's project, which opts in to projects whose game modules it lacks (`application::allow_missing_modules`), as an editor does, and so runs the native game's project too, and its unit tests, which link the tools API without `AlphaEngine::Engine`;
    the tool is built only with the engine's sources, since the installed package carries no tools contract.

  With `-DCONSUMER_FIND_PACKAGE=ON` they find the engine with `find_package(AlphaEngine)` instead: an installed package on `CMAKE_PREFIX_PATH` (CI's `package` job,
  with the engine's sources moved away) or the source tree `ALPHAENGINE_BASE` names (one `consumer` entry).
  It is its own CMake project, not part of `alpha_tests`.
- `cmake/` — checks of the engine's CMake helpers in CMake's script mode, which `scripts/check.sh` and CI's `tests` job run,
  each given a scratch directory (`cmake -DWORK_DIR=<dir> -P tests/cmake/<file>`):
  - `plugin_manifest_tests.cmake`, with no build, the rules of a plugin's manifest and of the engine versions it supports;
  - `package_dlc_tests.cmake`, with no build, the packaging of a game's chunks that do not ship, each taken out of its install folder and zipped on its own (`cmake/package_dlc.cmake`);
  - `package_patch_tests.cmake`, with no build, the packaging of a game's content patches, taken out of its install folder and zipped on their own (`cmake/package_patch.cmake`);
  - `package_web_tests.cmake`, with no build and no Emscripten, the finishing of a web game's install folder (`cmake/package_web.cmake`): its `_headers` for a threaded and a single-threaded build, its `index.html`, and the folders it refuses;
  - `runtime_files_tests.cmake`, which configures and builds a project of stub executables with Ninja (it needs ninja and a C compiler) to check that each run-time file `alpha_add_game()` copies reaches a directory several executables share through one build command,
    in the configurations that copy it alone, in a single-config and a multi-config build.
- `scripts/` — tests of the engine's scripts in Python's `unittest`, which `scripts/check.sh` and CI's `tests` job run: `serve_web_tests.py`, the web package server (`scripts/serve_web.py`) over a real socket, its headers, ranges and folder boundary.
- `module/` — the test modules (outside Windows): shared libraries built with `alpha_tests` that link no engine library and bind, as a test loads them, to the engine in `alpha_tests`,
  which exports its symbols for them.
  `test_module.cpp` registers a component type, a system, a listener and a log message there,
  so `runtime/module_state_tests.cpp` checks that a module library and the engine share one registry, log and settings;
  `module_library.cpp` is a game module library with its entry point,
  `linked_module_library.cpp` one as the static engine builds it (compiled into `alpha_tests` with `ALPHA_GAME_MODULE_LIBRARY_ENTRY`, on every platform), `mismatched_library.cpp` one built against another engine version and `no_entry_library.cpp` a shared library without the entry point,
  which `app/module_libraries_tests.cpp` loads, installs, refuses and unloads, and `reload_library.cpp`, built seven times (`RELOAD_BUILD`), what it reloads.
  They are compiled without GNU unique symbols, as a game module library is, so a library a test closes is unloaded.
- `core/`, `platform/`, `runtime/`, `assets/`, `rendering_engine/`, `app/`
  — one `<area>_tests.cpp` per area of the module of the same name (`core/pool_tests.cpp`, `runtime/scheduler_tests.cpp`, ...), listed in the directory's own `CMakeLists.txt` (`tests/core/CMakeLists.txt`, ...), which `tests/CMakeLists.txt` adds.
  `platform/` covers the pure SDL translations of `platform/sdl_input.hpp`,
  which is why `alpha_tests` also links SDL3, and, outside Windows, the crash handler, whose cases crash a forked child and read the report it leaves.

The target is a module of the include check (`cmake/module_includes.cmake`) like the engine libraries: a test includes engine headers by their path from the source root (`<runtime/scene.hpp>`),
its own helpers the same way (`<tests/support/test_support.hpp>`), and nothing from a module `alpha_world` and `alpha_app` do not reach (a game module).
`ALPHAENGINE_SOURCE_DIR` names the repository root, where a test finds the engine's own projects and test data, under `tests/fixtures/` and `tests/consumer/`.

## Reaching engine code without a window or GPU

- **No running engine.** Nothing here initialises a `runtime::engine`, and most tests construct none.
  A test that updates behaviours, scripted ones included, constructs one without calling `init` — so no window, GPU device or audio device comes up
  — and brings up only its script host (`scripts->init(services())`) and its scenes (`runtime/behavior_tests.cpp`);
  its clock is never ticked, so every delta is zero.
  Build the subsystem under test directly: a `core::event_bus`, a `core::input` initialised against that bus, a `runtime::scheduler` over a `core::time`, a `runtime::scene` (with `init` / `quit`),
  or a `runtime::scene_manager` over a default-constructed `rendering_engine::render_world`, which owns no GPU resource.
  A `runtime::physics::world` comes up against the test's own bus and job pool (`init(&events, jobs)`) and takes bodies through its `attach` calls with the `rigidbody_state` / `collider_state` a component would own.
  A scene reaches an engine only through the `runtime::engine_services` its scene manager was given (`scene_manager{world, &services}`): without them a behaviour is updated with zero deltas and the rigidbody,
  collider and audio components attach without a subsystem, and a test can hand a scene services that point at its own `core::time` and the like.
  Anything that uploads to the GPU stays out of the tests.
- **Input.** `core::input` reads only the raw input events `platform::window` emits,
  so a test emits `core::key_down`, `core::gamepad_connected`, ... on the bus itself and calls `begin_step` where the scheduler would.
- **Time.** A `core::time` that is never ticked keeps a zero frame delta; a test puts whole fixed steps in the accumulator with `accumulate` and lets `scheduler::run_frame` drain them.
  A step length that is a power of two keeps that arithmetic exact.
- **Scenes.** Plain components with `on_fixed_update(node&)` / `on_update(node&)` / `on_destroy()` / `on_active_changed(node&, bool)` hooks observe the scene.
  A hook changes the tree only through the scene's deferred commands (it may create nodes and add components at once); an immediate structural call from inside a traversal asserts in a Debug build.
- **GPU logic.** What the renderer and the Vulkan backend decide without a device is tested directly: the settings, the `gpu::` descriptor rules,
  and the backend's device-free decisions in `rendering_engine/gpu/backend/vulkan/vk_negotiate.hpp` (the target links the Vulkan headers, not the loader).
  No backend's device comes up here.
  What is built on a device — the material library and its templates, a pass's pipelines
  — is built on the null backend's device (`gpu::backend::null::null_device`, `rendering_engine/gpu/backend/null/null_device.hpp`), which hands out handles, keeps what is written to a buffer and the descriptors of its samplers and bind groups,
  and holds every pipeline to what its shaders' SPIR-V binds, as a backend does (`gpu::check_pipeline_bindings`), refusing one whose layouts do not match;
  it draws nothing, so a test reads what was built (`material_library_tests.cpp`), never an image.
  With `set_runs_compute` it stands in for a device that computes: a command encoder records compute passes,
  counting their dispatches (`dispatch_count`, `submit_count`), and a texture reads back as zeros,
  so a lighting bake's job runs through its steps to its end with every result zero (`lighting_bake_tests.cpp`: a dispatch a step with no budget, the same files as `bake_lighting`, a cancel that writes nothing and lets go of its textures and pipelines at once, and a node destroyed between steps).
- **Files.** Anything a test reads or writes goes in a `tests::temporary_directory` and is addressed by absolute path, which the VFS passes through without a mount,
  so no test changes the process-wide VFS — except one that needs a content root,
  as the asset database's root-relative paths do (`runtime/scene_guid_reference_tests.cpp`, `runtime/prefab_tests.cpp`): it mounts its temporary directory,
  checks first that nothing else is mounted, and unmounts it when done.
  An environment variable is set through `tests::scoped_environment_variable`.
- **Registered types.** A test file may register its own component types with a `REFLECT_TYPES()` block (the executable compiles it directly, so the static initialiser runs),
  under a name no engine type uses.

## Conventions

- Test cases are named `"<area>: <behaviour, as a sentence>"`;
  every other identifier follows the engine's naming (snake_case) and formatting, and the files carry the SPDX lines. clang-format and clang-tidy check `tests/` with the engine directories.
- A test describes the engine's current, intended behaviour and passes; a known bug is fixed (with its test) in its own change rather than captured as a failing or skipped test.
- No test depends on another's state or on the order the cases run in, and none needs the network.
- A check that compares floats bit for bit computes both sides at run time: given a constant input, an optimising compiler folds the test's side with its own correctly rounded maths,
  which can differ in the last bit from the run-time library the engine calls, so the test reads such an input back through a volatile first (`opaque` in `core/transform_tests.cpp`).
  CI's `build-linux` runs the tests from an optimised GCC build, where such a fold shows.

## Fixtures

`tests/fixtures/` holds the engine's test projects besides the consumer games:

- `minimal_game`, a game whose content is its startup scene and a script making a label that names no font, so it draws with the engine's built-in font (`assets/engine_content.hpp`);
  `scripts/check.sh` and CI's `tests` job cook it and check that the cooked build carries the default font and nothing else of the engine's content,
  and the unit tests read it with the consumer games' projects.
- `baked_room` is a closed room lit through a window: lightmapped walls (scaled copies of the crate model, whose meta asks for lightmap UVs), a sun that reaches only the floor through the window,
  an irradiance volume filling the room and a procedural sphere no lightmap covers;
  CI's `consumer` job bakes it with the native game's executable (`--project`, `--bake-lighting`) on lavapipe and `check_room.py` fails unless the far wall and the sphere, lit by the bake alone,
  are brighter in a screenshot of the baked run than of the unbaked one by a margin, printing each one's means.
  Its second project, `area_room.project.json`, is the same room with the sun replaced by a one-sided rect light facing down;
  the job bakes it the same way and `check_area_room.py` fails unless the ceiling, which the light never reaches, and the underside of the sphere are brighter baked by a margin.
- `area_shadow` is a floor under a floating blocker lit by a shadow-casting rect light, seen by a fixed camera;
  the same job runs it with the light's shadow and without it (`--shadowed-area-lights 0`) and `check_shadow.py` fails unless the floor under the blocker is darker with the shadow by its stated ratio and an open patch of the floor is lit the same,
  printing each patch's means.
- `dynamic_gi` is the window-lit room of `baked_room` with a dynamic irradiance volume around its inner faces and nothing baked, whose sun a script turns from behind the solid wall to the window half a second in;
  the same job runs it to a frame before the turn, 30 frames after it and long after it, and `check_dynamic_gi.py` fails unless the far wall and the sphere, lit by the probes alone,
  are brighter after the turn by a margin and near their settled light, printing each one's means and the dynamic irradiance pass's GPU time.
- `ui_animation` is a UI document whose card turns, grows, slides and changes colour in a looping keyframed animation, its child carried with it, beside a badge eased by a transition each time the loop's event comes round;
  run twice on one device with the same `--frame-time` (`--hdr-output scrgb --screenshot <file>.pfm`, which holds the UI), it gives the same capture byte for byte.
- `path_tracer_furnace` is a white, lossless sphere (`specular_factor` 0) in a uniform sky, the path tracer's white furnace;
  CI's `consumer` job path traces it twice through the software hierarchy and once through the hardware ray-tracing scene (`--path-trace 16`, `--path-trace-traversal`) and `check_furnace.py` fails unless the sphere is as bright as the sky around it within a tolerance and the rerun is the same bytes;
  the job then traces `area_shadow` through both traversals and fails unless the two images agree within a PSNR and SSIM (`scripts/compare_capture.py metric`).
- `path_tracer_textured` is a floor whose standard material reads an albedo map's checker of orange and blue, a normal map's ridges and a packed occlusion-roughness-metalness map's bands, under a box that glows only through its emissive map's stripes, its maps' metas in the colour spaces their data needs;
  CI's `consumer` job path traces it through both traversals, whose hits read the maps through the bindless tables and again from the map array (`--path-trace-map-array`), and `check_textured.py` fails unless the floor shows both colours of the checker and the box's face alternates between bright and dark, which a tracer reading the factors alone fails; each array image must agree with the bindless one, and the two traversals with each other, within a PSNR and SSIM.
- `path_tracer_leak` is a white floor, one-sided and normal-mapped with steep ridges, lit by a white sun from above over a green emitter its camera never sees;
  CI's `consumer` job path traces it through both traversals and `check_leak.py` fails unless the floor's green stays within a tolerance of its red, as it does only while no bounce off a turned normal passes through the floor.
- `cook_determinism` is a project whose content gives every kind of output the cook writes, with a meta beside every asset:
  textures (one cut into a virtual texture's pages), the crate model with lightmap UVs and a dense sphere that cooks into clusters, their hierarchy and pages,
  a Vorbis and a looping Opus clip, a string table, a fracture, a baked navigation mesh, a world whose cell gets an HLOD, a scene and a script,
  and a small walking figure (`models/figure.gltf`, its meta mapping its humanoid bones) with a motion database of its walk (`animation/figure.motiondb.json`);
  the cook tests cook it frozen from two copies at different paths, loose and archived, and compare every file byte for byte (and break it to see a frozen cook fail),
  `scripts/check.sh` and CI's `tests` job do the same with `alpha_cook`, and CI's `cook-across-systems` job compares its cooks from Linux, Windows and macOS.
- `sample_content/` holds copies of the few files of the sample games' content the unit tests read as real-world input: the crate model, its buffer,
  its texture and its scene (the cook tests) and two UI documents (the UI document tests);
  every scene file under `tests/fixtures/` is one a save writes byte for byte.
- `volumes/ball.nvdb` is a NanoVDB file the volume reader tests read, made with NanoVDB's own writer (v12.0.0's header-only `nanovdb::tools::build::Grid<float>`, `createNanoGrid` and `io::writeGrids`, uncompressed) rather than the engine's, so the reader is checked against another implementation:
  a grid `density` over voxels `(i, j, k)` of `[0, 24)³` holding `1 - r / 10` where `r`, the distance from voxel `(12, 12, 12)`, is under 10, and a grid `temperature` holding `1500 - 100 r` where `r` is under 5, each with a voxel size of 0.25 (`setTransform(0.25)`).
- `audio/` holds two half-second sine tones the Ogg decoder tests read,
  made with ffmpeg rather than the engine's own encoders so that the decoder is checked against another implementation: `sine_441hz_mono_44k.ogg`, 441 Hz, mono, 44.1 kHz Vorbis (`ffmpeg -f lavfi -i "sine=frequency=441:sample_rate=44100:duration=0.5" -ac 1 -c:a libvorbis -q:a 2 -map_metadata -1 -fflags +bitexact -flags:a +bitexact`), and `sine_480hz_stereo.opus`, 480 Hz, stereo with the right channel at half the left's amplitude,
  48 kbit/s Opus (`-i "sine=frequency=480:sample_rate=48000:duration=0.5" -filter_complex "[0]asplit[a][b];[b]volume=0.5[c];[a][c]amerge=inputs=2" -c:a libopus -b:a 48k`, with the same metadata and bit-exact flags).

The sample games' projects are AlphaSamples', which the engine's CI builds and smoke-runs against the engine (its `samples` job, `scripts/check.sh --samples <dir>`).
