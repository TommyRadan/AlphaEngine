# CLAUDE.md

This file orients a contributor working in this repository: what AlphaEngine is, how to build, run and check it, how the modules relate, and the conventions the code follows. It describes the architecture as it stands today; a detail that belongs to one feature, not the architecture, lives in a doxygen comment next to that code instead of here. Each module directory has a `CLAUDE.md` of its own with that module's detail, which Claude Code reads when it works there; this file holds what every change needs.

AlphaEngine is a C++20, single-executable real-time 3D engine. `runtime::engine` owns the SDL3-backed platform layer (`platform`: the window, input and the audio device), a Vulkan renderer (`rendering_engine`), Jolt Physics (`runtime::physics`), embedded Lua scripting via sol2 (`runtime/scripting`), and a scene graph of pooled nodes and components; gameplay is added through self-registering game modules under `external/`, and a **project** file (`projects/<name>/project.json`) says which of them to run, with which content. `app::application` (`app/`) runs a project: it resolves the project and the settings, owns the engine and runs the frame loop. It targets Windows (MSVC) and Linux (GCC/Clang); CI also builds it on macOS (Apple Clang) with the Vulkan backend on MoltenVK. There is no separate editor build and no `docs/` tree — the debug-only Dear ImGui overlay and gizmos of the `editor/` module are the closest thing to an editor, and reference material lives in doxygen comments next to the code they document.

## Build, run and check

- **Windows:** `./scripts/build.ps1` auto-detects the toolchain: MSVC via vcpkg at `C:\vcpkg` (the setup `scripts/setup-windows.ps1` produces), falling back to MSYS2 UCRT64 (Ninja + g++) at `C:\msys64`. Flags: `-Toolchain msvc|msys2`, `-Configuration Debug|Release|RelWithDebInfo|MinSizeRel` (default `Release`), `-Clean`.
- **Direct CMake (MSVC + vcpkg):**
  ```
  cmake -S . -B build -G "Visual Studio 17 2022" -A x64 \
    -DCMAKE_TOOLCHAIN_FILE=C:/vcpkg/scripts/buildsystems/vcpkg.cmake
  cmake --build build --config Release
  ```
- **Linux (Ninja):**
  ```
  cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug -DCMAKE_C_COMPILER=gcc -DCMAKE_CXX_COMPILER=g++
  cmake --build build --target AlphaEngine -j2
  ```
  Clang builds the same way with `-DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ -DCMAKE_CXX_FLAGS=-stdlib=libc++`; CI builds both. `AlphaEngine` links every game module, the showcases' included (see `external/CLAUDE.md`), and `alpha_demos` is another name for it; `cmake --build build --target alpha_tests` builds the unit tests, which the default build leaves out, and CI builds all three.
- **Unit tests:** `cmake --build build --target alpha_tests && ./Binaries/alpha_tests` builds and runs them (doctest; `--test-case=<pattern>` runs a subset, `--help` lists the options). They need no window, GPU, audio device or network; see `tests/CLAUDE.md`.
- **Output:** `Binaries/AlphaEngine.exe` (Ninja) or `Binaries/<Configuration>/AlphaEngine.exe` (the Visual Studio generator) on Windows; `Binaries/AlphaEngine` on Linux; the unit tests as `alpha_tests` beside it. Beside the engine the build also writes `project.json`, a copy of `projects/showcase/project.json` whose content root is the source tree's `content/`, so the binary runs the showcase with no arguments.
- **Running a project:** `./Binaries/AlphaEngine --project projects/<name>` (a project file, or the directory holding its `project.json`; `ALPHAENGINE_PROJECT` does the same) runs the showcase `<name>`: `fog`, `gltf` (set `ALPHAENGINE_GLTF` to a `.gltf` / `.glb`), `instanced`, `line`, `phong`, `points`, `post_tint`, `scene_graph`, `skybox`, `ui_clip`, or `showcase`, the default. See `app/CLAUDE.md`.
- **Installing and packaging:** `cmake --install build --prefix <dir>` stages a folder that runs wherever it is moved: the executable, a `project.json` beside it (`ALPHAENGINE_INSTALL_PROJECT`, the showcase by default, with its content root rewritten to the `content/` beside it), that content root as `content/`, every project under `projects/`, and on Windows the non-system DLLs the executable loads, the MSVC runtime in a Release-type configuration and, in Debug only, a validation layer staged beside the built executable; without `--prefix` it goes to `build/install`. `cmake --build build --target package` zips the same folder into `build/packages/AlphaEngine-<version>-<system>.zip`. See `cmake/packaging.cmake`.
- **The Vulkan SDK is a required build dependency on every platform**: `find_package(Vulkan REQUIRED)` runs unconditionally, and the Vulkan backend at `rendering_engine/gpu/backend/vulkan/` is the only GPU backend (`rendering_engine::graphics_settings::backend` — the engine's `settings->graphics.backend` — the `ALPHAENGINE_GRAPHICS_BACKEND` env var, or `--backend`, which accept `vulkan` and warn about any other value).
- SDL3, GLM, nlohmann/json (backs `settings.json`), glslang (GLSL → SPIR-V for the Vulkan backend), the Vulkan Memory Allocator, Dear ImGui + ImGuizmo (Debug builds only), Jolt Physics, KTX-Software (KTX2 texture loading), Lua + sol2 and doctest (the unit tests) are all fetched from source by CMake via `FetchContent`; no system package is needed for any of them. stb and cgltf (vendored, header-only) round out the stack.
- **Compiler warnings:** every first-party target builds with `-Wall -Wextra -Wformat=2 -Wnon-virtual-dtor -Woverloaded-virtual` on GCC / Clang (without `-Wmissing-field-initializers`, which flags designated initializers) and `/W4` on MSVC (`alpha_target_settings` in the root `CMakeLists.txt`); the fetched libraries' headers are system headers, so only first-party code is reported. `-DALPHAENGINE_WARNINGS_AS_ERRORS=ON` makes them errors; every CI build job and `scripts/check.sh` configure with it.
- **Link-time optimisation:** Release builds compile and link the first-party targets with LTO (GCC's `-flto`, Clang's ThinLTO, MSVC's `/GL` + `/LTCG`) wherever CMake's `CheckIPOSupported` finds the toolchain able to; the fetched libraries stay ordinary objects. `-DALPHAENGINE_LTO=OFF` turns it off. See the end of the root `CMakeLists.txt`.
- **Format and clang-tidy gates**, both run in CI on Linux with clang-format/clang-tidy 18:
  - `./scripts/check-style.ps1` (`-Fix` to rewrite in place) runs clang-format over every `.cpp`/`.hpp`/`.h` under `runtime/`, `core/`, `platform/`, `assets/`, `rendering_engine/`, `editor/`, `app/`, `external/`, `tests/`. See `.clang-format` (Allman braces, 4-space indent, 120 columns, pointer-left).
  - `./scripts/check-naming.ps1` (`-Fix` to apply renames) configures a Ninja `build-tidy/` directory for `compile_commands.json`, then runs clang-tidy's `readability-identifier-naming` check over the same nine directories. See `.clang-tidy` (snake_case).
  - `.clang-tidy` enables, besides the naming check, the `bugprone-*`, `performance-*` and `clang-analyzer-*` groups, with the checks left out of them listed there with their reasons, and makes every finding an error; a finding that is wrong at one site carries `NOLINT(<check>)` with the reason. The fetched libraries' and vendored headers are system headers, which clang-tidy does not report on.
  - The Linux equivalents (what CI actually runs):
    ```
    find core platform runtime assets rendering_engine editor app external tests -type f \( -name '*.cpp' -o -name '*.hpp' \) \
      | xargs clang-format-18 --style=file --dry-run -Werror
    cmake -S . -B build-tidy -G Ninja -DCMAKE_BUILD_TYPE=Debug -DCMAKE_EXPORT_COMPILE_COMMANDS=ON \
      -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++
    run-clang-tidy-18 -p build-tidy -quiet "(runtime|core|platform|assets|rendering_engine|editor|app|external|tests)/"
    ```
  - Every source, shader, CMake, script and workflow file under `core/`, `platform/`, `runtime/`, `assets/`, `rendering_engine/`, `editor/`, `app/`, `external/`, `tests/`, `shaders/`, `cmake/`, `scripts/`, the root `CMakeLists.txt` and `.github/workflows/` must start with the SPDX header (see Conventions below); CI checks this alongside clang-format.
- **Headless smoke run:** a Debug binary can run with no real display or GPU, on Mesa's lavapipe software Vulkan implementation with the Khronos validation layer, for a bounded number of frames:
  ```
  export VK_ICD_FILENAMES=/usr/share/vulkan/icd.d/lvp_icd.json VK_INSTANCE_LAYERS=VK_LAYER_KHRONOS_validation \
    ALPHAENGINE_GRAPHICS_BACKEND=vulkan SDL_AUDIO_DRIVER=dummy
  xvfb-run -a ./Binaries/AlphaEngine --width 640 --height 360 --frames 300 --fail-on-error
  ```
  `--fail-on-error` makes the run exit non-zero on any `[ERR]`/`[FTL]` log line, so a validation message fails it even without a crash. Add `VK_LAYER_ENABLES=VK_VALIDATION_FEATURE_ENABLE_SYNCHRONIZATION_VALIDATION_EXT` to the environment for the synchronization-validation variant, and `--project projects/<name>` to run another project than the default showcase. This smoke run checks the whole engine at run time; the unit tests check the logic that runs without a window or GPU.
- **One command for the CI checks on Linux:** `scripts/check.sh` runs the SPDX, clang-format and clang-tidy checks on the files that differ from `origin/master` (`--all` for every file), builds the `debug` preset with the unit tests, runs them, and does both smoke runs; `--demos` adds two runs (validation and synchronization validation, 120 frames) of every other project under `projects/`, `--release` builds the `release` preset and smoke-runs it without the validation layer, `--fix` reformats instead of failing, and `--help` lists the rest. Logs go to `build-logs/`. Besides the build packages it needs `clang-format-18`, `clang-tidy-18`, `libc++-18-dev`, `libc++abi-18-dev`, `xvfb`, `mesa-vulkan-drivers` and `vulkan-validationlayers`.
- **CPU profiler:** `-DALPHAENGINE_PROFILER=auto|on|off` (default `auto`: Debug configurations only) decides whether the `PROFILE_SCOPE` / `PROFILE_FRAME` / `PROFILE_THREAD` zones of `core/profiler.hpp` are compiled in; without them they compile to nothing.
- **Presets:** `CMakePresets.json` names the Linux configurations: `debug` (GCC, in `build/`), `debug-clang` (Clang + libc++), `tidy` (the clang-tidy database, in `build-tidy/`), `asan` (ASan + UBSan) and `release`; every preset but `debug` builds in `build-<preset>/`. All of them write executables to the same `Binaries/`, so the last build wins.
- **Reproducible captures:** `--frame-time <seconds>` makes the clock advance by a fixed step per frame instead of real time; `--screenshot <file.png>` writes the tonemapped image (before TAA / FXAA and before the UI and debug overlays) of the last frame of `--frames`, or of `--screenshot-frame <n>`; `--stats-out <file>` writes each frame's passes, draw statistics, graphics pipeline compiles and timings as JSON Lines; `--trace-out <file>` writes, at exit, the CPU profiler's zones as a Chrome trace (`chrome://tracing`, Perfetto), in a build with the profiler's zones. `scripts/check.sh --capture <dir>` writes both for every project it runs (`AlphaEngine.*` for the default project, `<project>.*` for the others), at 1/60 s per frame, and `scripts/compare_capture.py dir <a> <b>` compares two such directories: pixels within a tolerance, every statistic but the timings and the pipeline compiles exactly, and those side by side. Running the capture on `origin/master` and on a branch shows whether a change renders the same.

## Module map

Each module builds as a static library: `alpha_core` (`core/`), `alpha_platform` (`platform/`), `alpha_assets` (`assets/`), `alpha_rhi` (`rendering_engine/gpu/`), `alpha_render` (the rest of `rendering_engine/`), `alpha_world` (`runtime/`), `alpha_editor` (`editor/`) and `alpha_app` (`app/`), each linking the modules and third-party libraries it uses, as the root `CMakeLists.txt` states (see Dependency rules below). The `AlphaEngine` executable is built from `alpha_game`, an object library with the entry point (`app/main.cpp`), the game-module API and every game module (see `external/CLAUDE.md`); the project it runs names the modules to install (see `app/CLAUDE.md`).

- **`core`** (`alpha_core`) — the foundation, in plain C++ with no SDL: math, logging, settings, time, pools, the event bus, the job pool, input, the audio mixer, the VFS and the OS services core needs. See `core/CLAUDE.md`.
- **`platform`** (`alpha_platform`) — the OS through SDL3: the window and its event pump, the audio device, paths, log sinks and dynamic libraries. See `platform/CLAUDE.md`.
- **`assets`** (`alpha_assets`) — CPU decoders and importers (images, KTX2, fonts, meshes, mesh generators, glTF), with no GPU or renderer dependency. See `assets/CLAUDE.md`.
- **`runtime`** (`alpha_world`) — the composition root and world model: the engine, the scheduler and the frame, scenes, nodes, components and behaviours, render extraction, serialization and reflection, physics, animation and Lua scripting. See `runtime/CLAUDE.md`.
- **`rendering_engine`** (`alpha_render`) — the renderer, the render world and its proxies, the pass list and resource store, materials, renderables, the asset cache, debug drawing, lighting and cameras. See `rendering_engine/CLAUDE.md`.
- **`rendering_engine/gpu`** (`alpha_rhi`) — the backend-agnostic RHI, the Vulkan backend, shader compilation and lookup. See `rendering_engine/gpu/CLAUDE.md`.
- **`editor`** (`alpha_editor`) — the Debug-only Dear ImGui overlay, its panels and gizmos. See `editor/CLAUDE.md`.
- **`app`** (`alpha_app`) — the application: the project it runs (`project.json`), the engine, the frame loop and the start-up and shutdown around them. See `app/CLAUDE.md`.
- **`projects`** — one directory per project, each with its `project.json`: `showcase`, the default, and one per other showcase.
- **`external`** — gameplay as self-registering game modules: the shared modules, the demos and the showcase executables. See `external/CLAUDE.md`.
- **`shaders`** — the GLSL sources, embedded at build time. See `shaders/CLAUDE.md`.
- **`tests`** (`alpha_tests`) — the unit tests: a doctest executable linking the engine libraries, one file per area under the directory of the module it tests, run with no window, GPU or audio device. See `tests/CLAUDE.md`.

### Dependency rules

The root `CMakeLists.txt` states these rules as the modules' links. A module's public headers use the types of the modules it links `PUBLIC`, so those reach its dependents as well: `runtime` sees the `gpu::` interface through the renderer. The build enforces them: before a module compiles, its include check (`cmake/module_includes.cmake`) resolves every first-party header its sources include and fails the build, naming the file and line, on a header of a module that its links do not reach.

- `core` depends on nothing else in the tree — it is the foundation every other module builds on. Where it needs an OS service it declares an interface or hook and the engine wires the platform's implementation in: log sinks (`core::logging::add_sink`, `forward`, `set_level_observer`), the audio output and decoder, and the preference directory handed to `core::load_settings`.
- `platform` depends only on `core` (and SDL3), and `rendering_engine` does not depend on it: the engine hands the renderer the drawable's size and the aspect that stands in for an empty drawable as values in its `render_services`, the UI rect helpers take sizes, and the GPU device gets its surface as a `gpu::surface_desc`, its shader-cache directory through `gpu::set_default_shader_cache_directory` and a validation layer bundled beside the executable through `VK_LAYER_PATH`, all of which the engine sets up from the platform before the device comes up.
- `rendering_engine/gpu/` depends on `core` alone (plus Vulkan, VMA and glslang); nothing in it includes the rest of `rendering_engine`, which builds on it. One documented exception: in Debug builds it links ImGui, privately, because the Vulkan backend holds ImGui's Vulkan renderer behind `gpu::overlay_renderer`, so the editor draws its overlay without naming a graphics API. Every GPU backend carries its own ImGui renderer the same way.
- `assets` depends on `core` alone (plus the vendored stb and cgltf, and libktx): no `rendering_engine`, `gpu`, renderer or `runtime` include, so a tool, a world system or a worker thread can decode and import without the renderer. `rendering_engine`, `runtime` and `external` build on it.
- `runtime` depends on `rendering_engine`, not the reverse: `runtime/components` attaches `rendering_engine` types (materials, mesh sources, UI elements, cameras, lights) to nodes and the engine owns the renderer, the GPU device and the asset cache, while nothing under `rendering_engine/` includes a `runtime/` header. `rendering_engine` receives what it works through by injection: the renderer gets its subsystems and settings in the `render_services` handed to `renderer::init` and builds its passes against its device (the scene pass also against the job pool); a line, point cloud, instanced mesh or UI panel, or an `environment_probe`, takes the device from its creator at construction; and the asset cache takes its device and renderer at `init`. `runtime::physics::world` does not depend on `rendering_engine`: it fits colliders to the CPU-side bounds of what a node draws (`runtime/components/drawn_bounds.hpp`), and debug builds draw its colliders through the debug-draw functions (`runtime::physics::draw_debug`, `runtime/physics/physics_debug_draw.hpp`), which the editor calls after the render extraction; the renderer never reads the physics world.
- `editor` depends on `core`, `platform`, `runtime` and `rendering_engine` (plus ImGui, ImGuizmo and, through ImGui's platform backend, SDL3); nothing in them includes `editor/`, and only the application (`app/`) creates it. It reaches the engine through the `runtime::engine&` its `init` is handed.
- `app` depends on `runtime` (and through it everything below) and, privately, on `editor`, which it installs in Debug builds; only an executable's entry point (and the unit tests) build on it.
- `external` depends on `core`, `assets`, `runtime` and `rendering_engine`; nothing in those four, nor `app`, depends on `external`.
- **GLM types and functions are named only inside `core/math/`.** Every other module reaches vectors, matrices and quaternions through `core::math`.

## Frame lifecycle

`runtime::engine::tick()` runs each frame as an explicit schedule of stages, `input`, the fixed stage (`scripts_fixed` → `physics` → `post_physics`, once per fixed step), `update`, `animation`, `transform_propagation`, `audio` and `render_extract`, then the renderer. `runtime/CLAUDE.md` describes each stage and what runs in it.

## Conventions

- `snake_case` for every identifier — namespaces, classes, structs, enums, functions, variables — including in game modules; only macros (`UPPER_CASE`) and template parameters (`CamelCase`) differ.
- Allman braces, 4-space indent, 120-column limit, pointer-left (`int* p`, not `int *p`). See `.clang-format`.
- Explicit file lists in every `target_sources()`/`add_library()` call — no `file(GLOB ...)`.
- Logging goes through `core/log.hpp`'s `LOG_TRC`/`LOG_DBG`/`LOG_INF`/`LOG_WRN`/`LOG_ERR`/`LOG_FTL` macros, never a raw `printf`, `std::cout` or SDL's logging API. Per-frame or per-draw output is `LOG_TRC` only, dropped before formatting unless trace is enabled. The active level comes from the build type (`debug` in Debug, `info` otherwise) and the `ALPHAENGINE_LOG_LEVEL` environment variable (e.g. `info,gpu=trace`); each translation unit sets `LOG_CATEGORY` (`engine` by default) before its first include. `LOG_FTL` logs and flushes but does not abort — the call site throws right after. While the frame loop runs the log is buffered and reaches its sinks at the end of each frame, at once for a warning or worse, at exit and on a crash.
- **Comments** are doxygen (`@brief`, `@param`, ...) or an explanation of logic that is not obvious from the code around it; they describe the code as it is, never its history — no "was", "used to", "previously", "now", "no longer", "follow-up", and no issue or PR references, anywhere (code, comments, CMake, YAML, or this file). A detail a reader of the code needs belongs in a doxygen comment next to that code.
- Every new source, shader, CMake, script and workflow file starts with:
  ```
  // SPDX-License-Identifier: MIT
  // Copyright (c) 2015-2026 Tomislav Radanovic
  ```
  (`#` in place of `//` for CMake, YAML and shell/PowerShell files), followed by one blank line.
- Commits use Conventional-Commits-style prefixes (`feat:`, `fix:`, `refactor:`, `chore:`, `perf:`, `style:`, `docs:`, `ci:`, `cmake:`, `shaders:`, `scripts:`, `repo:`) with a lowercase imperative subject and, when the change needs explaining, a body wrapped at 72 columns that explains why rather than what. No attribution trailers. The repository is rebase-merged, so every commit must build on its own.
- Branches use `type/short-kebab-description` (e.g. `fix/log-va-list-forwarding`, `feature/fps-counter-overlay`).
- There is no `docs/` directory: this file is the architecture reference. The unit tests (`tests/`) and the headless smoke run above are the runtime checks; a change to engine logic that can run without a window or GPU should add or extend the unit tests that cover it.

## Workflow

- Work is tracked in GitHub issues, labelled by subsystem (`area: …`, plus `platform: …` for work specific to one OS) and by `priority: high / medium / low`. The roadmap tracking issue holds the order of the work, the decisions and the general rules. A large issue is split into sub-issues, one per PR.
- One PR per issue or sub-issue, on a `type/short-kebab-description` branch. The PR says `Closes #N` (or `Refs #N` for an earlier PR of a split issue) and follows `.github/pull_request_template.md`. Keep to the issue's scope, and list anything else found under the PR's "Out of scope".
- Before pushing, `scripts/check.sh` passes (with `--demos` when a showcase, or a render path one uses, changed). Windows (MSVC) is built only in CI.
- Claude Code: `.claude/settings.json` reformats a C++ file after every edit (`.claude/hooks/format-cpp.sh`) and pre-approves the build and check commands, and the `implement-issue` skill (`.claude/skills/implement-issue/`) takes an issue from branch to pull request.

## How to

- **Add a source file or directory:** append the file to its directory's `CMakeLists.txt` (`target_sources(alpha_<module> PRIVATE ...)`, the module the directory belongs to); for a new directory, give it its own `CMakeLists.txt` and add `add_subdirectory(...)` to the parent's.
- **Add a project:** a directory under `projects/` holding a `project.json` (see `app/CLAUDE.md`) that names the game modules to run and, relative to itself, the content root; run it with `AlphaEngine --project projects/<name>`.
- **Add a test:** add a `<area>_tests.cpp` under the `tests/` directory of the module it tests (or add `TEST_CASE`s to the file that already covers the area), list it in `tests/CMakeLists.txt`, and build and run `alpha_tests`. `tests/CLAUDE.md` has the conventions and how a test reaches engine code without a window or GPU.
- **Module-specific recipes** live with their modules: a render pass and a material in `rendering_engine/CLAUDE.md`; a component, a script and a system in `runtime/CLAUDE.md`; an editor panel in `editor/CLAUDE.md`; a game module in `external/CLAUDE.md`.

## CI

`.github/workflows/ci.yml` runs on every push and pull request to `master`:

- **`format`** (Ubuntu) — clang-format 18 `--dry-run -Werror` over `core/`, `platform/`, `runtime/`, `assets/`, `rendering_engine/`, `editor/`, `app/`, `external/`, `tests/`, plus the SPDX-header check over those directories and `shaders/`, `cmake/`, `scripts/`, `CMakeLists.txt` and `.github/workflows/`.
- **`tidy`** (Ubuntu, Clang 18 + libc++) — configures the tree for `compile_commands.json`, then runs `run-clang-tidy` (the checks `.clang-tidy` enables, every finding an error) over `core/`, `platform/`, `runtime/`, `assets/`, `rendering_engine/`, `editor/`, `app/`, `external/`, `tests/`.
- **`build-linux`** (matrix: GCC, Clang + libc++) — configures (with warnings as errors, like every build job) and builds the `AlphaEngine`, `alpha_demos` and `alpha_tests` targets on both Linux toolchains and runs the unit tests; it does not run the engine binaries.
- **`smoke`** (matrix: plain, ASan+UBSan) — builds a Debug binary and the unit tests, runs the unit tests (under the sanitizers in the second entry), then runs the binary headlessly under `xvfb-run` on Mesa lavapipe with the Khronos validation layer, on the default project twice (once with synchronization validation added), 300 frames each, then on every other project under `projects/` the same two ways, 120 frames each, and (plain entry only) installs the build, moves the install folder and runs it on the default project and `fog`, 60 frames each, failing on any `[ERR]`/`[FTL]`/validation-layer line.
- **`smoke-release`** — builds `AlphaEngine` in Release (GCC) and runs the default project the same way for 300 frames without the validation layer, failing on a non-zero exit or any `[ERR]`/`[FTL]` line.
- **`build`** (Windows, matrix: Debug/Release) — installs the Vulkan SDK, builds `AlphaEngine`, then `alpha_demos` and `alpha_tests` with MSVC, runs the unit tests, stages the Khronos validation layer next to a Debug binary, installs and packages the build (checking the folder's contents), and uploads both configurations as workflow artifacts.
- **`build-macos`** (arm64 macOS, Apple Clang, matrix: Debug/Release) — installs the LunarG Vulkan SDK (the Vulkan loader and MoltenVK), builds `AlphaEngine`, `alpha_demos` and `alpha_tests` with ccache as the compiler cache and warnings as errors, and runs the unit tests; it does not run the engine binaries.
- **`comment-artifacts`** — posts, or updates, a sticky pull-request comment linking to the workflow run's uploaded artifacts.
