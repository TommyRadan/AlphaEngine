# CLAUDE.md

This file orients a contributor working in this repository: what AlphaEngine is, how to build, run and check it, how the modules relate, and the conventions the code follows.
It describes the architecture as it stands today; a detail that belongs to one feature, not the architecture, lives in a doxygen comment next to that code instead of here.
Each module directory has a `CLAUDE.md` of its own with that module's detail, which Claude Code reads when it works there; this file holds what every change needs.

AlphaEngine is a C++20 real-time 3D engine that games build against.
`runtime::engine` owns the SDL3-backed platform layer (`platform`: the window, input and the audio device), a Vulkan renderer (`rendering_engine`), Jolt Physics (`runtime::physics`),
embedded Lua scripting via sol2 (`runtime/scripting`), and a scene graph of pooled nodes and components;
gameplay is a game's content — scene files and Lua scripts under its content root — or its native C++ game modules, which the game registers with the application by name,
beside the engine's own built-in content (`engine_content/`, read as `engine:/<path>`, which a game's content overrides by path),
and the game's **project** file (`project.json`) says which startup scene and which modules to run, with which content.
A game is a repository of its own that adds the engine (a git submodule, say) and defines its executable with `alpha_add_game()`;
the engine's repository holds no game: the showcases and the native sample are games in the AlphaSamples repository (`https://github.com/TommyRadan/AlphaSamples`), built on the engine that way.
`app::application` (`app/`) runs a project: it resolves the project and the settings, owns the engine and runs the frame loop.
It targets Windows (MSVC) and Linux (GCC/Clang); CI also builds it on macOS (Apple Clang), where it renders through its Metal backend by default and the Vulkan backend runs on MoltenVK.
The engine has no editor: it offers extension points for tools (`runtime/tool.hpp`) and a tools contract for building one (`AlphaEngine::tools`; see the build section below),
which a tool such as the editor, [AlphaEditor](https://github.com/TommyRadan/AlphaEditor), a repository of its own that builds on the engine as a git submodule, plugs into.
There is no `docs/` tree: reference material lives in doxygen comments next to the code they document.

## Build, run and check

- **Windows:** `./scripts/build.ps1` builds the CMake project in the current directory (the engine's own when that has no `CMakeLists.txt`; `-SourceDir` names another), so a game's or a tool's repository runs it from its root as `.\alpha\scripts\build.ps1`, and lists the executables it built. It auto-detects the toolchain: MSVC via vcpkg at `C:\vcpkg` (the setup `scripts/setup-windows.ps1` produces, with the build tools, CMake and the Vulkan SDK), falling back to MSYS2 UCRT64 (Ninja + g++) at `C:\msys64`.
  Flags: `-Toolchain msvc|msys2`, `-Configuration Debug|Development|Release|RelWithDebInfo|MinSizeRel` (default `Release`), `-Clean`.
- **Direct CMake (MSVC + vcpkg):**
  ```
  cmake -S . -B build -G "Visual Studio 17 2022" -A x64 \
    -DCMAKE_TOOLCHAIN_FILE=C:/vcpkg/scripts/buildsystems/vcpkg.cmake
  cmake --build build --config Release
  ```
- **Linux (Ninja):**
  ```
  cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug -DCMAKE_C_COMPILER=gcc -DCMAKE_CXX_COMPILER=g++
  cmake --build build -j2
  ```
  Clang builds the same way with `-DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ -DCMAKE_CXX_FLAGS=-stdlib=libc++`; CI builds both.
  The default build makes the module libraries and the tools a game's build runs, `alpha_cook` and `alpha_shaderc`; the engine defines no executable of a game.
  `cmake --build build --target alpha_tests` builds the unit tests, which the default build leaves out.
- **As a subproject of a game:** a game adds the engine with `add_subdirectory(<engine root> alpha)` (a git submodule, say) and defines its executable with `alpha_add_game(<name> [PROJECT <project.json> [CONTENT <dir>]] [VARIANTS <variants.json>] [SOURCES ...] [NO_MAIN] [SERVER] [PLUGINS <plugin>...] [MODULE_LIBRARIES <library>...])` (`cmake/AlphaEngineGame.cmake`),
  which links `AlphaEngine::Engine`,
  the public API (the `<alpha/...>` headers and the engine headers they reach, and no other engine header) and everything it needs to link, and the engine's `main`, compiles the game's table of precompiled shader variants from the engine's manifest and the game's (`variants.json` beside `project.json`),
  holds the game's sources to the `<alpha/...>` headers, gives a game with no `SOURCES` an empty `app::register_modules`,
  writes the `project.json` beside the executable (with the engine's built-in content directory as its `content.engine_root` default) and copies the run-time files of a tools build beside it;
  `AlphaEngine::cook` and `AlphaEngine::shaderc` are the tools a game's build runs, and those names and `alpha_add_game()` are the contract, not the module libraries.
  A tool (an editor, AlphaEditor) builds the same way against the **tools contract**: `AlphaEngine::tools` (the tools API: every engine header and the engine as a game links it,
  the static modules or the shared engine, with the build settings `AlphaEngine::Engine` carries, so the tool's unit tests link it alone),
  `AlphaEngine::imgui` (Dear ImGui and ImGuizmo in the tools configurations), the tools gate as the `ALPHAENGINE_TOOLS_ENABLED` property of either contract target,
  `alpha_target_settings()` for the engine's warnings and `alpha_windows_manifest()` on its targets `alpha_add_game()` does not define, as a game's other targets take them;
  its executable is `alpha_add_game(... NO_MAIN)` with a `main` that registers the tool (see `cmake/AlphaEngineGame.cmake`).
  The scripts a game's checks run are part of the contract as well,
  in the directory `ALPHAENGINE_SCRIPTS_DIR` names (the source tree's `scripts/`, the package's `lib/cmake/AlphaEngine/scripts/`): `record_shader_variants.py`,
  which keeps the game's `variants.json` in step with its runs and checks it (`--check --game`),
  reading the engine's manifest from the tree or the package it is in, `compare_capture.py`, `compare_cook.py` and, for a web game, `serve_web.py` (a package folder served with its `_headers` and range requests) and `run_web_game.mjs`, each stating its stability tier in its description (unstable).
  The API's names are in namespace `alpha` and each `<alpha/...>` header states its stability tier (see `app/CLAUDE.md`);
  the engine's version is the root `project()`'s, which `<alpha/version.hpp>` carries to code and `ALPHAENGINE_VERSION` to the game's build, and `alpha_add_game(... MIN_VERSION <min>)`,
  or `alpha_require_engine_version(<min>)` after `add_subdirectory`, fails the game's configure on an older engine.
  CMake 3.25 is the minimum.
  The top-level-only settings — the default build type, the Development configuration in a multi-config generator's list, `Binaries/`, LTO (`ALPHAENGINE_LTO`), the install rules and the package
  — apply only when the engine is the top-level project, and `ALPHAENGINE_BUILD_TESTS` (the unit tests) defaults on only there.
  The engine's settings that take effect only before the top-level `project()` call,
  Development among a multi-config generator's configurations and the oldest macOS the build runs on (`CMAKE_OSX_DEPLOYMENT_TARGET` 13.3), are in one file, `cmake/AlphaEnginePreProject.cmake`,
  which the root `CMakeLists.txt` includes at the top level and a game includes before its own `project()`, from the source tree or the package (`lib/cmake/AlphaEngine/`), as `tests/consumer/` does;
  without it, `ALPHAENGINE_DEVELOPMENT_CONFIGURATION` adds Development to a game's list.
  A game supplies its own copy of a third-party library through FetchContent,
  which keeps the first declaration of a name: it declares the same name (`SDL3`, `glm`, `json`, `vma`, `JoltPhysics`, `ktx`, `harfbuzz`, ...;
  another version, a local `SOURCE_DIR`, or `FIND_PACKAGE_ARGS` for an installed package with the targets the engine links) before adding the engine, or sets `FETCHCONTENT_SOURCE_DIR_<NAME>`;
  every dependency is declared `SYSTEM`.
  A game's modules may also be built into a **game module library** with `alpha_add_game_module(<name> SOURCES ...)`,
  whose `ALPHA_GAME_MODULE_LIBRARY(name)` block (`<alpha/module.hpp>`) is its entry point,
  and which the game names in `alpha_add_game(... MODULE_LIBRARIES <name>)` and its project in `module_libraries`;
  the same sources and CMakeLists.txt build it in either of the engine's forms.
  With the shared engine it is a shared library, `<name>.dll` / `.so` / `.dylib`, which the application loads, refusing one built against another engine version,
  toolset or configuration (`app/module_libraries.hpp`, `runtime/game_module_library.hpp`),
  so a runner with no game code of its own, or an editor, runs the game's modules, and a tools build reloads it while the game runs when it is rebuilt,
  or on a key (`modules.hot_reload`, `modules.reload_key`), its components and behaviours carried across with their fields;
  with the static engine it is linked into the game's executable, which links its entry point under its name as it starts,
  and the application finds it there instead of loading it (`app/linked_module_libraries.hpp`) and never reloads it, so the same `project.json` runs either form.
  The engine's form stays a choice of the whole build tree (`ALPHAENGINE_SHARED`, off by default): the intended use is the shared engine and module libraries in a tools build (Debug,
  Development) for development (one editor for any game, hot reload),
  and for a shipped Release build the static engine with the modules linked into one executable (link-time optimisation across engine and game,
  nothing to mismatch) or the shared engine with the module libraries beside it, as the game chooses;
  `alpha_package_game()` packages either.
  A game opts into **plugins**, engine extensions that live outside the engine's repository (an FMOD integration, a platform SDK), with `alpha_add_game(... PLUGINS <name>...)` (`cmake/plugins.cmake`): a plugin is a directory with a manifest, `alpha_plugin.json` (its name, its version, the engine versions it supports, compared with `ALPHAENGINE_VERSION`, its CMake entry point and its content directory),
  found in the game's `plugins/<name>/`, then the `ALPHAENGINE_PLUGIN_PATH` cache and environment variables, then a directory registered with `alpha_add_plugin_directory()`, and added to the build once;
  its entry point builds its code with `alpha_add_plugin(<name> [SOURCES ...] [REGISTER <function>] [MODULE_LIBRARY <target>])`,
  whose registration function the game's `app::register_plugins` (written by `alpha_add_game()`, called by the runner) calls to offer the plugin's game modules and settings sections (`<alpha/settings.hpp>`),
  a game module library of its own, and its content, read as `<name>:/<path>`, cooked into the game's package.
  A game is packaged with `alpha_package_game()` (see Installing and packaging below).
  `tests/consumer/` holds two minimal games built this way, one of a scene and Lua alone and one with a native game module,
  a material whose shader is in its content and a plugin (`plugins/consumer_greeter/`) (also built as a game module library that a runner with no game code of its own runs,
  `module_game/`: loaded with the shared engine, linked in with the static engine), and, in a tools configuration, a minimal tool built on the tools contract,
  which CI's `consumer` job configures, builds, runs, packages and runs from the unpacked packages on Linux, Windows and macOS, against the static and the shared engine (the tool in Development, on Linux against both and on Windows and macOS against the shared engine, where it is built and run but not packaged).
  See the top of the root `CMakeLists.txt`.
- **The shared engine:** `-DALPHAENGINE_SHARED=ON` (the `shared` preset; off by default) builds the engine modules, with the third-party libraries inside but for SDL,
  which builds as a shared library of its own beside it (so a tool's Dear ImGui SDL3 backend and the engine share one SDL), into one shared library, `AlphaEngine.dll` / `libAlphaEngine.so` / `libAlphaEngine.dylib`, which `AlphaEngine::Engine`, and so a game's executable, links in place of the static modules;
  the unit tests and the tools reach the engine's internals and link the static modules in both forms.
  It exports only what `ALPHA_API` marks: the engine's code is compiled with hidden visibility on GCC and Clang,
  and after every link `cmake/check_exports.cmake` fails the build on an exported symbol outside the engine's namespaces and reports how many it exports.
  The library goes beside the executables in `Binaries/`,
  `alpha_add_game()` copies it and SDL's DLL beside a game's executable on Windows, which loads a DLL from there, and an install puts it beside the executable,
  which finds it through `$ORIGIN` / `@loader_path`.
  See `cmake/shared_engine.cmake`.
- **As an installed package:** `cmake --install build --component sdk --prefix <dir>` installs the engine as a package a game finds with `find_package(AlphaEngine <min> REQUIRED)` (the `sdk` component, which a plain `cmake --install` leaves out; `ALPHAENGINE_INSTALL_PACKAGE`, on at the top level): the `<alpha/...>` headers and the engine headers they reach,
  the engine's static libraries and the third-party ones they link, the runner's objects, `alpha_cook`, `alpha_shaderc`, the DXC library and the engine's built-in content (`bin/engine_content/`) in `bin/`,
  in a tools configuration the binaries of the engine's shader variants as a tools build compiles them (`bin/engine_shader_cache/`, written by `alpha_shaderc --cache-out`), which a tools build of a game seeds its local derived data store from, so it compiles none of them (`runtime/shader_binary_cache.hpp`),
  in the shared form the shared engine library,
  and `AlphaEngineConfig.cmake` with `alpha_add_game()`, `alpha_package_game()`, `alpha_target_settings()`, `alpha_windows_manifest()` and the scripts a game's checks run (`ALPHAENGINE_SCRIPTS_DIR`) (with the engine's `variants.json`, from which `alpha_shaderc` compiles a game's table of shader variants,
  and the engine's feature selection: `<alpha/config.hpp>`, `ALPHAENGINE_FEATURES` and the check of a game's `FEATURES` and of the feature headers it includes),
  giving the same `AlphaEngine::` targets as the build from source.
  Installing the component from builds of several configurations into one prefix holds them all, and a single-config game build of a configuration the package lacks fails at `find_package`.
  A package for other machines is built with `ALPHAENGINE_LTO=OFF` and without the samples and tests; it carries no tools contract, so a tool such as the editor builds from the engine's sources.
  The same `find_package` call, given `HINTS $ENV{ALPHAENGINE_BASE} ${ALPHAENGINE_BASE}` (or the submodule's directory), finds a source tree through its `cmake/AlphaEngineConfig.cmake`,
  which adds the engine with `add_subdirectory()`.
  CI's `package` job builds, installs and uploads the package per OS and configuration (Debug, Development,
  Release) and builds and runs the consumer games against it with the engine's sources moved away.
  See `cmake/install_package.cmake`.
- **Unit tests:** `cmake --build build --target alpha_tests && ./Binaries/alpha_tests` builds and runs them (doctest; `--test-case=<pattern>` runs a subset, `--help` lists the options).
  They need no window, GPU, audio device or network; see `tests/CLAUDE.md`.
- **Output:** `Binaries/` (`Binaries/<Configuration>/` with the Visual Studio generator) holds the libraries, `alpha_cook`, `alpha_shaderc` and the unit tests, `alpha_tests`.
- **A dedicated server:** `--backend null` (`graphics.backend` `null`) runs any game's executable headless, with no window, GPU or audio device:
  the null GPU backend (`rendering_engine/gpu/backend/null/`) under the renderer, SDL's events subsystem alone in place of the window,
  every stage of the frame but the render extraction and the renderer, paced at `graphics.headless_frame_rate` (see `runtime/CLAUDE.md`).
  `alpha_add_game(<server> SERVER ...)` defines a game's server executable, which runs headless whatever its settings name and reads its own project file, `<server>.project.json`,
  so it shares the directory of its game (`tests/consumer/lua_game` builds one).
  A build with every GPU backend off has the null backend alone, and links no GPU or windowing library.
  `scripts/server.Dockerfile` builds a Linux container image of a server, packaged with `alpha_package_game(<server>)`.
- **The web build:** with Emscripten's toolchain (the `web` and `web-release` presets, which find it through the `EMSDK` environment variable;
  CI pins the emsdk release in its `web` job) the engine and its games build to WebAssembly (`cmake/web.cmake`):
  static (`ALPHAENGINE_SHARED` fails the configure),
  with WebAssembly threads (`ALPHAENGINE_WEB_THREADS`, on by default: `-pthread`, the job pool's workers and the I/O thread on the `ALPHAENGINE_WEB_THREAD_POOL` web workers the page makes as it loads, the most threads the engine starts, `alpha::config::thread_limit`; a cross-origin-isolated page)
  or single-threaded (`OFF`: the job pool starts no worker and the I/O requests are served between frames, `ALPHA_WITH_THREADS` 0, on any page),
  with WebAssembly exceptions, and without networking, the native GPU backends or the tools, so every configuration runs on the precompiled shader table and no Vulkan SDK or DXC is needed;
  it renders through the WebGPU backend on the browser's WebGPU (`ALPHAENGINE_WITH_WEBGPU`, on by default there; emdawnwebgpu, the port Emscripten carries, `cmake/webgpu.cmake`),
  the page requesting the device before `main()` runs (`cmake/web/webgpu.js`), from the table's WGSL, which the host `alpha_shaderc` built with the WebGPU backend writes;
  the threaded build mixes its audio on an AudioWorklet (`platform/web_audio_output.hpp`), the single-threaded one through SDL's Web Audio on the main thread;
  the crash handler, run-time library loading and the shader compiler are compiled out;
  the preference directory, with the save games, the settings and the input bindings, persists in the browser's IndexedDB (`cmake/web/preferences.js`), without the shader cache or the `engine.log` mirror.
  The host tools run on the build machine: `ALPHAENGINE_HOST_TOOLS` names a directory holding a native `alpha_cook` and `alpha_shaderc` (with WebGPU, one built with `ALPHAENGINE_WITH_WEBGPU`),
  else a native build of them runs as an external project (`ALPHAENGINE_HOST_C_COMPILER`, `ALPHAENGINE_HOST_CXX_COMPILER`).
  `alpha_add_game()` writes `<game>.html`, `.js`, `.wasm` and `.data`, the last Emscripten's preloaded file package holding the cooked `project.json`, mounted at `/` where the page's executable finds it,
  and beside them the project's content cooked into one archive, `content.apak`, which the engine reads by range over HTTP (`platform/web_content.hpp`): the page fetches what the engine reads at once before `main()` runs (`cmake/web/content.js`), a worker fetches a range as it reads it and the main thread's reads are fetched ahead (`core::byte_source::fetch`);
  the page's URL query is the command line (`<game>.html?--frames=60&--backend=null`), and `SERVER` is refused.
  `alpha_package_game()` packages a web game as a folder a web host serves (`cmake/package_web.cmake`): the page (`cmake/web/shell.html`, or a page of the game's own that it names in `ALPHAENGINE_WEB_SHELL` before `alpha_add_game()`; again as `index.html`), its `.js`, `.wasm` and `.data`, `project.json` and the content cooked into `content.apak` (always archived), and a `_headers` file naming the headers the host sends (`Accept-Ranges`, the WebAssembly MIME type and, for a threaded build, the cross-origin-isolation headers), zipped as on the desktop;
  a folder that lacks one of those files or carries a shader compiler or a native library fails the install.
  A threaded build's package carries a single-threaded build of the same game too when `ALPHAENGINE_WEB_SINGLE_THREADED_BUILD` names its build tree (under `single-threaded/`), and its page loads the threaded build where the host sends the isolation headers (`crossOriginIsolated`) and the single-threaded one where it does not;
  `node scripts/run_web_game.mjs <game>.html [--isolated] -- <options>` runs a game in headless Chromium, with WebGPU on SwiftShader, and exits with its exit code,
  and with `--input <steps.json>` drives it with clicks, keys, touches, the pointer lock's exit, the tab hidden and shown and the page reloaded, and checks its log for the lines the file expects (`tests/consumer/web_input/`);
  given a package folder in place of a page it serves it through `scripts/serve_web.py` (`--no-isolation` leaves out the isolation headers), and any `[ERR]` or `[FTL]` line fails the run;
  the unit tests run under Node (`node Binaries/alpha_tests.js`; threaded, `main` on a worker of its own, `PROXY_TO_PTHREAD`).
- **Running a game:** a game's executable (`alpha_add_game()`) runs the project whose `project.json` the build wrote beside it,
  or `--project <path>` (a project file, or the directory holding its `project.json`; `ALPHAENGINE_PROJECT` does the same).
  The engine's own example games are `tests/consumer/` (one of a scene and Lua alone, one with a native game module and a material whose shader is in its content);
  the showcases are AlphaSamples' (`AlphaSamples --project projects/<name>`, see its `CLAUDE.md`).
  See `app/CLAUDE.md`.
- **Cooking:** `./Binaries/alpha_cook <project dir> <output dir>` (built with the engine, and with every game `alpha_add_game()` defines) cooks a project's content for a shipped build
  — textures to KTX2 with their mips,
  glTF models to the engine's cooked model format (their meshes optimised for the GPU, with levels of detail, and lightmap UVs where their meta asks for them),
  baked navigation meshes (`--bake-navmesh`) checked,
  the rest copied,
  the engine's built-in assets the project uses (`--engine-content <dir>` names the engine's content, by default the one beside `alpha_cook` or in the source tree;
  `--engine-asset engine:/<path>` keeps one a native module loads),
  and an asset manifest in place of the `.meta` files — and writes a `project.json` beside it,
  and a release manifest, `release_manifest.json` (`assets/release_manifest.hpp`: the project's `content_version` and every cooked file of each chunk with its size and SHA-256),
  against which `alpha_cook --patch-against <release_manifest.json>` also writes a content patch, an archive per chunk, `content[.<chunk>].patch.<content_version>.apak`, holding the files added or changed since, the chunk's asset manifest (which names the version) and the files removed since as removed paths, which the engine mounts above the release in version order (`runtime/content_chunks.hpp`),
  so the game's executable runs the cooked build with `--project <output dir>` with no source model or image present;
  `alpha_cook --archive` packs the cooked content into one archive, `<output dir>/content.apak`, which the engine mounts as its content root;
  a project's `chunks` (`assets/content_chunks.hpp`) cook each into a content root of its own beside it, `content.<chunk>` or `content.<chunk>.apak`, and a reference into a chunk the referencing asset's chunk does not require fails the cook, naming both, unless a script makes it (a script asks whether the chunk is mounted before it loads from it).
  Each asset is a unit of its own, and `alpha_cook --jobs <n>` cooks that many at once (`cook_options::jobs`, the hardware's threads by default), a world after the rest, the report summed in record order;
  The cook is deterministic: the same sources and metas cooked by the same tool build on the same OS give the same bytes, wherever they lie and however many cook at once;
  `alpha_cook --frozen`, what a build machine runs, writes no meta file and fails, naming the file, where a source has no meta or a meta would be rewritten;
  `scripts/compare_cook.py <a> <b>` lists the files two cooks differ in (inside an archive too).
  The processors' output goes through the derived data cache (`assets/derived_data_cache.hpp`), keyed by the SHA-256 of everything it is made from:
  a local store (`--ddc <dir>`, `ALPHAENGINE_DDC`, else the user's cache directory) trimmed to `--ddc-limit` MiB after each cook, and a store shared with other machines (`--ddc-shared <dir>`, `ALPHAENGINE_DDC_SHARED`);
  `--no-ddc` cooks without it and `alpha_cook --ddc-trim` only trims;
  the shared store may be a team's `alpha_ddc_server` (built with the engine beside `alpha_cook`, installed with the package), `--ddc-shared http://<host>:<port>` with `--ddc-token` (`assets/ddc_http.hpp`, plain HTTP for a trusted network, linked into the build tools alone).
  `alpha_cook --coordinator <url>` hands the assets another machine can cook (textures, models, fractures, encoded clips: `assets::remote_cook_unit`) to the workers of a build coordinator (`alpha_build_coordinator`, `assets/build_coordinator.hpp`), each an `alpha_cook --worker <url>` of the same engine version, operating system and features, their files and output travelling through the shared store, and then cooks as it would alone, so the cook is the same bytes whatever the workers did.
  A game's build hands its shader table and its cook to one when the cache variable `ALPHAENGINE_BUILD_COORDINATOR` names the coordinator and `ALPHAENGINE_DDC_SHARED` (else the environment's) the shared store (`cmake/AlphaEngineGame.cmake`): `alpha_add_game()`'s shader table of a configuration without the tools and its web cook, and `alpha_package_game()`'s cook, pass them on, the tokens staying in the environment the tools read (`ALPHAENGINE_BUILD_COORDINATOR_TOKEN`, `ALPHAENGINE_DDC_TOKEN`).
  See `assets/cook.hpp`, which also names the processors whose output can differ across operating systems, and why.
- **Installing and packaging:** a game is installed and packaged with `alpha_package_game(<game> [ARCHIVE] [PROJECT <project.json>] [PROJECTS <dir>] [PATCH_AGAINST <release_manifest.json>])` (`cmake/packaging.cmake`): `cmake --install build --prefix <dir>` (`--component <game>` for one game of several) stages a folder that runs wherever it is moved: the executable,
  the `project.json` and the project's content cooked by `alpha_cook` at install time (`content/`, or `content.apak` with `ARCHIVE`),
  the engine content the game uses among it (under `engine/`, so the game needs no engine content directory),
  the shared engine,
  SDL's shared library and the game module libraries the game runs with `ALPHAENGINE_SHARED`,
  on Windows the non-system DLLs the executable loads and the MSVC runtime in every configuration but Debug,
  on macOS the Vulkan SDK's loader, which the executable links, in Debug and Development only,
  the DXC library (with its validator, `dxil.dll`, on Windows) and, in Debug and Development only, the Vulkan SDK's validation layer, which `alpha_add_game()` copies beside the built executable; without `--prefix` it goes to `build/install`.
  `cmake --build build --target package` zips the folder into `build/packages/<game>-<version>-<system>.zip` (with several games packaged, one `<project>-<version>-<system>-<game>.zip` each).
  A project's chunks that ship (`chunks`, `assets/content_chunks.hpp`) are cooked into the folder beside `content/`;
  each chunk that does not ship (`"ships": false`) is downloadable content, taken out of the folder and zipped on its own as `build/packages/dlc/<game>-<version>-<system>-<chunk>.zip` (`cmake/package_dlc.cmake`), which a player unpacks beside the game's content.
  With `PATCH_AGAINST <release_manifest.json>` (an earlier release's, which every install writes into the folder) the cook writes a content patch as well, taken out of the folder and zipped as `build/packages/patch/<game>-<version>-<system>-patch-<content_version>.zip` (`cmake/package_patch.cmake`).
  The engine's own build installs and packages no game (its `sdk` install component is the engine itself, below): `tests/consumer/` packages its two games,
  and AlphaSamples its runner with every project beside it (`PROJECTS`).
- **The Vulkan SDK is a required build dependency on every platform**: `find_package(Vulkan REQUIRED)` runs unconditionally (DXC and SPIRV-Cross come from it where it has them),
  and the Vulkan backend at `rendering_engine/gpu/backend/vulkan/` is the default GPU backend everywhere but macOS.
  On Windows the Direct3D 12 backend at `rendering_engine/gpu/backend/d3d12/` (built on Windows only, linking `d3d12`, `dxgi` and `dxguid`) is another,
  and a build for macOS has the Metal backend, its default, at `rendering_engine/gpu/backend/metal/` (built for Apple platforms only, on Apple's metal-cpp, with SPIRV-Cross translating the engine's SPIR-V to the Metal Shading Language: the Vulkan SDK's, or a pinned fetch;
  both set up by `cmake/metal.cmake`; see `rendering_engine/gpu/CLAUDE.md`);
  and a build with `ALPHAENGINE_WITH_WEBGPU` has the WebGPU backend at `rendering_engine/gpu/backend/webgpu/`, on native Dawn (`cmake/webgpu.cmake`; see `rendering_engine/gpu/CLAUDE.md`);
  `rendering_engine::graphics_settings::backend` — the engine's `settings->graphics.backend` — the `ALPHAENGINE_GRAPHICS_BACKEND` env var,
  or `--backend` pick one (`vulkan`, `d3d12`, `metal`, `webgpu`), and a backend the build does not have falls back to the build's default backend (`rendering_engine::default_graphics_backend`: Metal, else Vulkan, else Direct3D 12, else WebGPU, of those it has) with a warning.
  `graphics.d3d12_adapter` (`--d3d12-adapter hardware|warp`, `ALPHAENGINE_D3D12_ADAPTER`) puts the Direct3D 12 device on WARP, Windows' software rasterizer, and `graphics.d3d12_debug_layer` (`--d3d12-debug-layer auto|off|on|gpu`, `ALPHAENGINE_D3D12_DEBUG_LAYER`) turns its debug layer on (`auto`: in Debug builds; `gpu` adds GPU-based validation),
  whose messages reach the log as `[ERR]` / `[WRN]` lines.
- SDL3,
  GLM,
  nlohmann/json (backs `settings.json`),
  the Vulkan Memory Allocator,
  the D3D12 Memory Allocator (Windows only),
  Dear ImGui + ImGuizmo (tools builds only: Debug and Development),
  Jolt Physics,
  KTX-Software (KTX2 texture loading),
  meshoptimizer (the cook step's mesh optimisation and levels of detail),
  xatlas (the cook step's lightmap UVs),
  Recast and Detour (recastnavigation: navigation meshes, path queries and the crowd, with the engine's physics),
  HarfBuzz (text shaping, `assets/text_shaping.hpp`),
  Yoga (the flexbox layout of UI documents, `rendering_engine/ui/flex_layout.hpp`),
  libogg,
  libvorbis and libopus (the audio's Ogg Vorbis and Opus decoders and the cook step's encoders, with the engine's audio only),
  yojimbo (the network transport's UDP connections, reliability, fragmentation, encryption and network simulator, with netcode,
  reliable and the libsodium subset it carries; with the engine's networking only),
  Lua + sol2 and doctest (the unit tests) are all fetched from source by CMake via `FetchContent`;
  no system package is needed for any of them.
  stb and cgltf (vendored, header-only) round out the stack,
  with the shader headers of AMD FidelityFX Super Resolution 2.2 (vendored unmodified under `vendor/fsr2/`, MIT), which the engine embeds with its own shaders,
  and the frame interpolation shader headers of AMD FidelityFX SDK 1.1.4 (vendored unmodified under `vendor/fsr3/` in the SDK's layout, MIT, an include root of the shader compiler's).
  PNanoVDB (vendored unmodified under `vendor/pnanovdb/`, Apache-2.0), NanoVDB's portable reader of sparse volume grids, is the one reader of a grid the CPU (`assets/volume_grid.hpp`) and the shaders share.
  DXC, the HLSL compiler (HLSL → SPIR-V, and DXIL for the Direct3D 12 backend),
  is the Vulkan SDK's where the SDK has one (the LunarG SDK on Windows and macOS), else a pinned, SHA-256-checked prebuilt Linux x86-64 release CMake downloads (`ALPHAENGINE_DXC=auto|sdk|fetch`, `cmake/dxc.cmake`);
  its library (`dxcompiler.dll`, `libdxcompiler.so`, `libdxcompiler.dylib`) is loaded at run time, never linked, from beside the executable,
  where the build copies it and the install of a tools build stages it.
  Only a tools build (Debug, Development) compiles shaders at run time;
  every other configuration runs on the shader variants the build tool `alpha_shaderc` compiles for each game from the engine's `shaders/variants.json` and the game's own `variants.json` (see `shaders/CLAUDE.md`) and ships without DXC.
  `alpha_shaderc --coordinator <url>` hands its variants to the workers of a build coordinator, `alpha_build_coordinator` (`assets/build_coordinator.hpp`, built and installed with `alpha_cook`), each an `alpha_shaderc --worker <url>` of the same engine version, build type and compiler, through a shared derived data cache, and the table is the same bytes as one compiled alone.
- **Compiler warnings:** every first-party target builds with `-Wall -Wextra -Wformat=2 -Wnon-virtual-dtor -Woverloaded-virtual` on GCC / Clang (without `-Wmissing-field-initializers`,
  which flags designated initializers) and `/W4` on MSVC (`alpha_target_settings()` in `cmake/AlphaEngineGame.cmake`,
  which `alpha_add_game()` applies to a game's executable and a game or a tool calls on its other targets, from the engine's sources or an installed package);
  the fetched libraries' headers are system headers, so only first-party code is reported.
  `-DALPHAENGINE_WARNINGS_AS_ERRORS=ON` makes them errors; every CI build job and `scripts/check.sh` configure with it.
- **Link-time optimisation:** Release builds compile and link the first-party targets with LTO (GCC's `-flto`, Clang's ThinLTO,
  MSVC's `/GL` + `/LTCG`) wherever CMake's `CheckIPOSupported` finds the toolchain able to;
  the fetched libraries stay ordinary objects.
  `-DALPHAENGINE_LTO=OFF` turns it off.
  See the end of the root `CMakeLists.txt`.
- **Format and clang-tidy gates**, both run in CI on Linux with clang-format/clang-tidy 18:
  - `./scripts/check-style.ps1` (`-Fix` to rewrite in place) runs clang-format over every `.cpp`/`.hpp`/`.h` under `runtime/`, `core/`, `platform/`, `assets/`, `rendering_engine/`, `app/`, `tests/`.
    See `.clang-format` (Allman braces, 4-space indent, 120 columns, pointer-left).
  - `./scripts/check-naming.ps1` (`-Fix` to apply renames) configures a Ninja `build-tidy/` directory for `compile_commands.json`,
    then runs clang-tidy's `readability-identifier-naming` check over the same nine directories.
    See `.clang-tidy` (snake_case).
  - `.clang-tidy` enables, besides the naming check, the `bugprone-*`, `performance-*` and `clang-analyzer-*` groups, with the checks left out of them listed there with their reasons,
    and makes every finding an error;
    a finding that is wrong at one site carries `NOLINT(<check>)` with the reason.
    The fetched libraries' and vendored headers are system headers, which clang-tidy does not report on.
  - The Linux equivalents (what CI actually runs):
    ```
    find core platform runtime assets rendering_engine app tests -type f \( -name '*.cpp' -o -name '*.hpp' \) \
      | xargs clang-format-18 --style=file --dry-run -Werror
    cmake -S . -B build-tidy -G Ninja -DCMAKE_BUILD_TYPE=Debug -DCMAKE_EXPORT_COMPILE_COMMANDS=ON \
      -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++
    run-clang-tidy-18 -p build-tidy -quiet "(runtime|core|platform|assets|rendering_engine|app|tests)/"
    ```
  - Every source, shader, CMake, script and workflow file under `core/`, `platform/`, `runtime/`, `assets/`, `rendering_engine/`, `app/`, `tests/`, `shaders/`, `cmake/`, `scripts/`,
    the root `CMakeLists.txt` and `.github/workflows/` must start with the SPDX header (see Conventions below);
    CI checks this alongside clang-format.
- **Headless smoke run:** a Debug game's executable can run with no real display or GPU, on Mesa's lavapipe software Vulkan implementation with the Khronos validation layer,
  for a bounded number of frames (here a consumer game built from `tests/consumer/` in Debug, or AlphaSamples' runner):
  ```
  export VK_ICD_FILENAMES=/usr/share/vulkan/icd.d/lvp_icd.json VK_INSTANCE_LAYERS=VK_LAYER_KHRONOS_validation \
    ALPHAENGINE_GRAPHICS_BACKEND=vulkan SDL_AUDIO_DRIVER=dummy
  xvfb-run -a <game executable> --width 640 --height 360 --frames 300 --fail-on-error
  ```
  `--fail-on-error` makes the run exit non-zero on any `[ERR]`/`[FTL]` log line, so a validation message fails it even without a crash.
  Add `VK_LAYER_ENABLES=VK_VALIDATION_FEATURE_ENABLE_SYNCHRONIZATION_VALIDATION_EXT` to the environment for the synchronization-validation variant,
  and `--project <dir>` to run another project than the one beside the executable.
  A smoke run checks the whole engine at run time; the unit tests check the logic that runs without a window or GPU.
- **One command for the CI checks on Linux:** `scripts/check.sh` runs the SPDX, clang-format and clang-tidy checks on the files that differ from `origin/master` (`--all` for every file),
  builds the `debug` preset with the unit tests, runs them, and cooks the minimal game fixture (`tests/fixtures/minimal_game`) frozen,
  checking that it carries the engine's default font and nothing else of the engine's content,
  cooks it and `tests/fixtures/cook_determinism` twice, frozen, from copies at two paths, loose and archived, and compares the cooks byte for byte (`scripts/compare_cook.py`),
  checks the rules of a plugin's manifest (`tests/cmake/plugin_manifest_tests.cmake`), the packaging of a game's downloadable chunks and content patches (`tests/cmake/package_dlc_tests.cmake`, `tests/cmake/package_patch_tests.cmake`) and the finishing of a web game's package (`tests/cmake/package_web_tests.cmake`), the web package server (`tests/scripts/serve_web_tests.py`) and checks that each run-time file `alpha_add_game()` copies reaches a directory several executables share through one build command (`tests/cmake/runtime_files_tests.cmake`);
  `--samples <dir>` then builds an AlphaSamples checkout (`git clone https://github.com/TommyRadan/AlphaSamples`) against this tree and runs the samples' own check (their `scripts/check.sh --engine <this tree>`): the showcases' runner smoke-run on its default project with validation,
  synchronization validation and the async compute passes forced to run as async work, and the shader variants the runs compiled held to the engine's manifest and the runner's;
  with `--samples`, `--demos` adds every sample project with validation and synchronization validation and the cooked `crate` (loose and archived), `streaming` and `lod` projects,
  `--release` the Release build of the samples and its runs without the validation layer, failing a run that loads the shader compiler, and `--capture <dir>` a capture of every project run.
  `--game <dir> --game-binary <executable>` checks a game built on the engine instead (smoke runs of its executable on its project with validation and synchronization validation, and its shader variants held to the engine's manifest and the game's; the engine's own steps skipped),
  `--web` (given an activated emsdk and Playwright) runs CI's `web` job, both legs: the engine and its unit tests under Node, the consumer games in headless Chromium, the web input game driven, and each game packaged and run from its package through `scripts/serve_web.py`, the threaded leg's with the single-threaded leg's builds beside, run with and without the isolation headers.
  `--fix` reformats instead of failing, and `--help` lists the rest.
  Logs go to `build-logs/` (the samples' to their checkout's).
  Besides the build packages it needs `clang-format-18`, `clang-tidy-18`, `libc++-18-dev`, `libc++abi-18-dev`, `python3`, `xvfb`, `mesa-vulkan-drivers` and `vulkan-validationlayers`.
- **Configurations:** `Debug` (unoptimised, with the tools and asserts), `Development` (optimised with debug information — RelWithDebInfo's flags without `NDEBUG`
  — with the tools and asserts) and `Release` (optimised, with neither; what ships);
  `RelWithDebInfo` and `MinSizeRel` keep CMake's own flags and, like Release, have no tools.
  The tools are:
  - Dear ImGui and ImGuizmo (`AlphaEngine::imgui`, which a tool draws with) and the GPU backends' overlay renderers
  - shader, script, texture and game module library hot reload
  - the CPU profiler's zones by default
  - the debug-draw pass
  - the ground grid (hidden until a tool, or `--ground-grid`, shows it)
  - the script debugger
  - the validation layer

  The root `CMakeLists.txt` writes the condition once, as `ALPHAENGINE_TOOLS_ENABLED`, and every gate of the build uses it;
  the code tests the `ALPHAENGINE_TOOLS` definition it adds (public on `alpha_core`), never `_DEBUG`, which marks the unoptimised Debug configuration alone.
  A multi-config generator (Visual Studio, Ninja Multi-Config) lists Development among its configurations; the `development` preset builds it with GCC on Linux.
- **Engine features:** `cmake/features.cmake` makes the optional subsystems options, every one on by default where the platform has it:
  - `ALPHAENGINE_WITH_AUDIO` (`core/audio`, `platform/audio_device`, the audio components, SDL's audio subsystem, libogg, libvorbis and libopus and the cook step's audio encoding)
  - `ALPHAENGINE_WITH_D3D12` (Windows)
  - `ALPHAENGINE_WITH_METAL` (Apple platforms)
  - `ALPHAENGINE_WITH_NETWORKING` (yojimbo, the network transport `core/net`, the engine's network hub `runtime/networking.hpp`, replication `runtime/replication` and the `replicated` component,
    and Lua's `net` table)
  - `ALPHAENGINE_WITH_PHYSICS` (Jolt, `runtime/physics`, the rigidbody, collider, character controller, joint, ragdoll, destructible and soft body components, the ragdoll assets and the debris pool,
    Lua's `physics` table,
    and navigation: Recast and Detour, `runtime/navigation`, the navigation components, Lua's `navigation` table, and AI perception: `runtime/ai/perception`, the perception components,
    Lua's `perception` table)
  - `ALPHAENGINE_WITH_SCRIPTING` (Lua and sol2, `runtime/scripting`)
  - `ALPHAENGINE_WITH_TOOLS` (off, Debug and Development build without the tools, as Release does, and `AlphaEngine::imgui` links nothing, so a tool such as the editor has none of its tools)
  - `ALPHAENGINE_WITH_VULKAN`
  - `ALPHAENGINE_WITH_WEBGPU` (off by default on the desktop: the WebGPU backend on native Dawn, fetched with its dependencies, `cmake/webgpu.cmake`; a build with it makes no `sdk` package; on by default in the web build, on the browser's WebGPU)

  A feature that is off leaves its sources, its third-party library and the components, systems, bindings and tests built on it out of the build;
  the engine's members of it (`engine::physics`, ...) are compiled out and its `engine_services` pointer stays null;
  a scene file's component of it loads as a placeholder.
  The choices reach code through the generated `<alpha/config.hpp>` (an include directory of `alpha_core`'s, so every module and game code see it): `ALPHA_WITH_<FEATURE>` is 1 or 0, tested with `#if`,
  and `alpha::config` holds the same as constants;
  the umbrella `<alpha/alpha.hpp>` includes only the headers of the features the build has, and `<alpha/physics.hpp>`, `<alpha/audio.hpp>`,
  `<alpha/scripting.hpp>` and `<alpha/networking.hpp>` are an `#error` without theirs.
  A game sets the options before it adds the engine (cache entries, or variables of its CMakeLists.txt),
  and names what it uses with `alpha_add_game(... FEATURES <feature>...)`: the configure fails when the engine lacks one,
  and the include check rejects a game source that includes the header of an optional feature outside them;
  `ALPHAENGINE_FEATURES` lists the build's features by name.
- **CPU profiler:** `-DALPHAENGINE_PROFILER=auto|on|off` (default `auto`: the tools configurations, Debug and Development,
  only) decides whether the `PROFILE_SCOPE` / `PROFILE_FRAME` / `PROFILE_THREAD` zones of `core/profiler.hpp` are compiled in;
  without them they compile to nothing.
- **Presets:** `CMakePresets.json` names the Linux configurations: `debug` (GCC, in `build/`),
  `debug-clang` (Clang + libc++),
  `debug-ccache` and `debug-sccache` (`debug` through ccache or sccache as the compiler launcher),
  `tidy` (the clang-tidy database, in `build-tidy/`),
  `asan` (ASan + UBSan),
  `development`,
  `release` and `shared` (Debug with `ALPHAENGINE_SHARED`),
  every one with every engine feature,
  and three feature sets: `no-physics` and `no-scripting` (Debug, GCC) and `release-minimal` (Release, GCC, without physics, audio or scripting); every preset but `debug` builds in `build-<preset>/`.
  All of them write to the same `Binaries/`, so the last build wins.
  The compiler caches take their remote store from the environment, as each reads it itself: ccache from `CCACHE_REMOTE_STORAGE` (a folder, `file:/mnt/share/ccache`, an HTTP server, `http://host/ccache`, or Redis, `redis://host`; `CCACHE_REMOTE_ONLY` skips the local cache),
  sccache from its own variables (`SCCACHE_REDIS_ENDPOINT`, `SCCACHE_WEBDAV_ENDPOINT`, or `SCCACHE_BUCKET` with `SCCACHE_REGION` for S3; the official releases have every backend, Ubuntu's package none of the remote ones),
  so a team shares one store across machines and CI with no change to the presets.
- **Reproducible captures:**
  - `--frame-time <seconds>` makes the clock advance by a fixed step per frame instead of real time;
  - `--screenshot <file.png>` writes the tonemapped image at the output resolution (after the temporal upscaler, before FXAA and before the UI and debug overlays) of the last frame of `--frames`,
    or of `--screenshot-frame <n>`;
  - `--screenshot <file.pfm>` writes that frame as floats (in HDR output the composition target, the UI included, with highlights over SDR white);
  - `--stats-out <file>` writes each frame's passes, draw statistics, the view's light counts, graphics pipeline compiles, device memory by category, the texture streamer's residency and the streamed meshes' cluster pages,
    the particles' counts, the shader compiles the caches served (the shared layer's among them), the Lua state's memory, the network's traffic (with the engine's networking), the mixer's real and virtual voices (with the engine's audio) and timings as JSON Lines;
  - `--trace-out <file>` writes, at exit, the CPU profiler's zones as a Chrome trace (`chrome://tracing`, Perfetto), in a build with the profiler's zones;
  - `--ai-record <file>` writes, at exit, what the AI agents did over the run's last `--ai-record-seconds` (30 by default) of game time, frame by frame, in a tools build (`runtime/ai/ai_recorder.hpp`), for a tool to scrub through.

  `scripts/check.sh --samples <dir> --capture <dir>` writes both for every sample project it runs (`AlphaSamples.*` for the default project, `<project>.*` for the others), at 1/60 s per frame, as `--game ... --capture <dir>` does for a game,
  and `scripts/compare_capture.py dir <a> <b>` compares two such directories: pixels within a tolerance,
  every statistic but the timings, the pipeline compiles, the device memory, the texture streaming, the script memory and the audio voices exactly, and those side by side.
  Running the capture on `origin/master` and on a branch shows whether a change renders the same.
  `scripts/compare_capture.py metric <a> <b> --min-psnr <dB> --min-ssim <s>` scores two screenshots that are not meant to match pixel for pixel (the same scene through two render paths),
  or every screenshot two such directories share, by the PSNR and SSIM of their luma against the thresholds the caller states, with each run's timing side by side.
  `--bake-lighting <dir>` bakes the startup scene's lightmaps and irradiance volumes on the GPU before the first frame,
  writes them into its file and exits (see `app/CLAUDE.md`), so a level is baked headless, on lavapipe in CI's `consumer` job;
  the same scene, options and seed bake the same files on the same device, driver and build configuration.

## Module map

Each module builds as a static library: `alpha_core` (`core/`), `alpha_platform` (`platform/`), `alpha_assets` (`assets/`), `alpha_rhi` (`rendering_engine/gpu/`),
`alpha_render` (the rest of `rendering_engine/`), `alpha_world` (`runtime/`) and `alpha_app` (`app/`), each linking the modules and third-party libraries it uses,
as the root `CMakeLists.txt` states (see Dependency rules below).
A game's executable is defined with `alpha_add_game()` (`cmake/AlphaEngineGame.cmake`): it links `AlphaEngine::Engine` and a runner,
an object library holding `main` (`alpha_runner`, `app/runner/main.cpp`), which calls the game's entry point, `app::register_modules`, or with `NO_MAIN` a `main` of the game's own,
as a tool's executable has to register the tool.
The project a game runs names the modules to install (see `app/CLAUDE.md`).
The engine defines no game of its own: `tests/consumer/` holds two minimal ones, and AlphaSamples the showcases and the native sample.

- **`core`** (`alpha_core`) — the foundation,
  in plain C++ with no SDL: math, logging, settings, time, pools, the event bus, the job pool, input, the audio mixer, the network transport, the VFS and the OS services core needs.
  See `core/CLAUDE.md`.
- **`platform`** (`alpha_platform`) — the OS through SDL3: the window and its event pump, the audio device, paths, log sinks and dynamic libraries.
  See `platform/CLAUDE.md`.
- **`assets`** (`alpha_assets`) — CPU decoders and importers (images, KTX2, fonts, meshes, mesh generators, glTF) and the asset database (a GUID per asset in a `.meta` sidecar),
  with no GPU or renderer dependency.
  See `assets/CLAUDE.md`.
- **`runtime`** (`alpha_world`)
  — the composition root and world model: the engine, the scheduler and the frame, scenes, nodes, components and behaviours, render extraction, serialization and reflection, physics, navigation, behaviour trees, state trees and environment queries, animation, the gameplay framework (game modes, players and their pawns, spawn points, the camera manager) and Lua scripting.
  See `runtime/CLAUDE.md`.
- **`rendering_engine`** (`alpha_render`) — the renderer, the render world and its proxies,
  the pass list and resource store, materials, renderables, the asset cache, debug drawing, lighting, decals and cameras.
  See `rendering_engine/CLAUDE.md`.
- **`rendering_engine/gpu`** (`alpha_rhi`) — the backend-agnostic RHI, the Vulkan backend, shader compilation and lookup.
  See `rendering_engine/gpu/CLAUDE.md`.
- **`app`** (`alpha_app`) — the application: the project it runs (`project.json`), the engine, the frame loop and the start-up and shutdown around them;
  and the public API game code includes, `<alpha/...>` (`app/include/alpha/`).
  See `app/CLAUDE.md`.
- **`engine_content`** — the engine's built-in content, the files the engine itself loads (the default UI font): mounted read-only under the VFS prefix `engine:/` below the game's content root,
  so a game overrides one by placing a file at `engine/<path>` in its own content;
  installed beside the executable, and the cook copies into a game's cooked build only what it uses.
  `AlphaEngine::Engine`'s `ALPHAENGINE_ENGINE_CONTENT_DIR` property names it to a game's build.
  See `assets/engine_content.hpp`.
- **`shaders`** — the HLSL sources, embedded at build time.
  See `shaders/CLAUDE.md`.
- **`tests`** (`alpha_tests`) — the unit tests: a doctest executable linking the engine libraries, one file per area under the directory of the module it tests, run with no window, GPU or audio device.
  See `tests/CLAUDE.md`.

### Dependency rules

The root `CMakeLists.txt` states these rules as the modules' links.
A module's public headers use the types of the modules it links `PUBLIC`, so those reach its dependents as well: `runtime` sees the `gpu::` interface through the renderer.
The build enforces them: before a module compiles,
its include check (`cmake/module_includes.cmake`) resolves every first-party header its sources include and fails the build, naming the file and line, on a header of a module that its links do not reach.

- `core` depends on nothing else in the tree — it is the foundation every other module builds on.
  Where it needs an OS service it declares an interface or hook and the engine wires the platform's implementation in: log sinks (`core::logging::add_sink`, `forward`, `set_level_observer`),
  the audio output and decoder, and the preference directory handed to `core::load_settings`.
- `platform` depends only on `core` (and SDL3),
  and `rendering_engine` does not depend on it: the engine hands the renderer the drawable's size and the aspect that stands in for an empty drawable as values in its `render_services`,
  the UI rect helpers take sizes, and the GPU device gets its surface as a `gpu::surface_desc`,
  its shader-cache directory through `gpu::set_default_shader_cache_directory` and a validation layer bundled beside the executable through `VK_LAYER_PATH`,
  all of which the engine sets up from the platform before the device comes up.
- `rendering_engine/gpu/` depends on `core` alone (plus Vulkan, VMA and, loaded at run time, DXC); nothing in it includes the rest of `rendering_engine`, which builds on it.
  One documented exception: in tools builds it links ImGui, privately, because the Vulkan backend holds ImGui's Vulkan renderer (and the Metal backend ImGui's Metal renderer) behind `gpu::overlay_renderer`,
  so a tool draws its overlay without naming a graphics API.
  Every GPU backend carries its own ImGui renderer the same way.
  The build tool `alpha_shaderc`, whose `main` is there (`shaderc_main.cpp`), links `assets` as well, to generate the shaders of a game's material graphs as the engine serves them;
  the `alpha_rhi` library does not.
- `assets` depends on `core` alone (plus the vendored stb, cgltf and PNanoVDB, libktx, meshoptimizer, xatlas and, with the engine's physics, Recast and Detour): no `rendering_engine`, `gpu`,
  renderer or `runtime` include, so a tool, a world system or a worker thread can decode and import without the renderer.
  `rendering_engine`, `runtime` and game code build on it.
- `runtime` depends on `rendering_engine`,
  not the reverse: `runtime/components` attaches `rendering_engine` types (materials, mesh sources, UI elements, cameras, lights) to nodes and the engine owns the renderer,
  the GPU device and the asset cache, while nothing under `rendering_engine/` includes a `runtime/` header.
  `rendering_engine` receives what it works through by injection: the renderer gets its subsystems and settings in the `render_services` handed to `renderer::init` and builds its passes against its device (the scene pass also against the job pool);
  a line, point cloud, instanced mesh or UI panel, or an `environment_probe`, takes the device from its creator at construction;
  and the asset cache takes its device and renderer at `init`.
  `runtime::physics::world` does not depend on `rendering_engine`: it fits colliders to the CPU-side bounds of what a node draws (`runtime/components/drawn_bounds.hpp`),
  and debug builds draw its colliders through the debug-draw functions (`runtime::physics::draw_debug`, `runtime/physics/physics_debug_draw.hpp`),
  which a tool (the editor) calls after the render extraction;
  the renderer never reads the physics world.
- A tool, such as the editor (AlphaEditor, a repository of its own), is built outside the engine: it depends on `app` (and through it everything below) through the tools API,
  `AlphaEngine::tools` (`alpha_tools_api`: the public API and every engine header; `app/CMakeLists.txt`), plus `AlphaEngine::imgui`.
  Nothing in the engine includes or links a tool;
  a tool's executable, defined with `alpha_add_game(... NO_MAIN)`, registers it with `app::application::add_tool` from its own `main`,
  and the tool reaches the engine through the `runtime::tool_context` its `init` is handed (`runtime/tool.hpp`).
- `app` depends on `runtime` (and through it everything below), and on no tool; only an executable's entry point, a tool and the unit tests build on it.
- Game code (a game's modules and entry point, `tests/consumer/`'s, AlphaSamples') depends on `app` and reaches the engine only through its public API,
  the `<alpha/...>` headers under `app/include/alpha/`: every game `alpha_add_game()` defines links `alpha_api` through `AlphaEngine::Engine`,
  whose include path holds those headers and the engine headers they reach (see the next rule) and nothing else of the engine, and the include check holds its sources to those headers and,
  should they live inside the engine's source tree, their own files (`cmake/AlphaEngineGame.cmake`), and the runner to the same headers.
  Nothing in the engine depends on game code.
- **The public API's include boundary.** The source root is a `PRIVATE` include directory of each engine target (the root `CMakeLists.txt`), so it reaches no game code.
  `app/api_headers.cmake` lists every engine header the `<alpha/...>` headers reach, directly or through one another;
  `alpha_api` (`app/CMakeLists.txt`), which `AlphaEngine::Engine` and the runners link,
  puts on the include path the `<alpha/...>` headers and, for each listed header, a generated forwarding header at the same path.
  A build step before `alpha_app` compiles (`cmake/check_api_headers.cmake`) fails on an engine header the API reaches that the list lacks,
  and on an entry it no longer reaches: a change that widens the API adds the header to the list.
  A tool compiles against the **tools API** instead, `alpha_tools_api`,
  which puts the source root on its include path: the tool interface (`runtime/tool.hpp`) and the internals a tool edits are not part of `<alpha/...>`, so game code never sees them.
- **GLM types and functions are named only inside `core/math/`.** Every other module reaches vectors, matrices and quaternions through `core::math`.
  The math headers define their functions inline and include GLM through `core/math/detail/glm.hpp`, so GLM's headers are a public (system) include of `alpha_core`;
  no file outside `core/math/` includes them or names `glm::`.

## Frame lifecycle

`runtime::engine::tick()` runs each frame as an explicit schedule of stages, `input`, the fixed stage (`scripts_fixed` → `physics` → `post_physics`, once per fixed step), `update`, `animation`,
`transform_propagation`, `audio` and `render_extract`, then the renderer.
`runtime/CLAUDE.md` describes each stage and what runs in it.

## Conventions

- **`ALPHA_API`** (`<core/export.hpp>`, generated into the build tree) marks what the shared engine exports.
  A declaration in a header the public API reaches (an `<alpha/...>` header or one listed in `app/api_headers.cmake`),
  or one of the engine's internals a tool calls through the tools API (`AlphaEngine::tools`), that the engine defines out of line carries it: a class with an out-of-line member,
  a virtual function or static data, as `class ALPHA_API name` (after any `[[...]]` attribute), and a free function, before its return type.
  An inline function, a template or a class with nothing out of line goes without.
  It expands to nothing in the static form; a missing one shows as an undefined symbol when the `shared` preset links a game, or a tool (`tests/consumer/`'s, in CI's shared tools entry).
- **Global state** has one home, in the engine binary, behind an exported accessor defined out of line;
  nothing process-wide lives in a header's inline function or template, and a type's identity across binaries is its `core::type_key`, never an address.
  Memory crosses binaries freely (one C runtime, `/MD` on Windows); code does not outlive its library.
  See `core/CLAUDE.md`.
- `snake_case` for every identifier — namespaces, classes, structs, enums, functions, variables — including in game modules; only macros (`UPPER_CASE`) and template parameters (`CamelCase`) differ.
- Allman braces, 4-space indent, 120-column limit, pointer-left (`int* p`, not `int *p`).
  See `.clang-format`.
- Explicit file lists in every `target_sources()`/`add_library()` call — no `file(GLOB ...)`.
- Logging goes through `core/log.hpp`'s `LOG_TRC`/`LOG_DBG`/`LOG_INF`/`LOG_WRN`/`LOG_ERR`/`LOG_FTL` macros, never a raw `printf`, `std::cout` or SDL's logging API.
  Per-frame or per-draw output is `LOG_TRC` only, dropped before formatting unless trace is enabled.
  The active level comes from the build type (`debug` in the tools builds, Debug and Development, `info` otherwise) and the `ALPHAENGINE_LOG_LEVEL` environment variable (e.g. `info,gpu=trace`);
  each translation unit sets `LOG_CATEGORY` (`engine` by default) before its first include.
  `LOG_FTL` logs and flushes but does not abort — the call site throws right after.
  While the frame loop runs the log is buffered and reaches its sinks at the end of each frame, at once for a warning or worse, at exit and on a crash.
- **Comments** are doxygen (`@brief`, `@param`, ...) or an explanation of logic that is not obvious from the code around it;
  they describe the code as it is, never its history
  — no "was", "used to", "previously", "now", "no longer", "follow-up", and no issue or PR references, anywhere (code, comments, CMake, YAML, or this file).
  A detail a reader of the code needs belongs in a doxygen comment next to that code.
- Every new source, shader, CMake, script and workflow file starts with:
  ```
  // SPDX-License-Identifier: MIT
  // Copyright (c) 2015-2026 Tomislav Radanovic
  ```
  (`#` in place of `//` for CMake, YAML and shell/PowerShell files), followed by one blank line.
- Commits use Conventional-Commits-style prefixes (`feat:`, `fix:`, `refactor:`, `chore:`, `perf:`, `style:`, `docs:`, `ci:`, `cmake:`, `shaders:`, `scripts:`, `repo:`) with a lowercase imperative subject and,
  when the change needs explaining, a body wrapped at 72 columns that explains why rather than what.
  No attribution trailers.
  The repository is rebase-merged, so every commit must build on its own.
- Markdown is written one sentence per line, with enumerations as lists of one item per line, so that parallel changes touch different lines.
- Branches use `type/short-kebab-description` (e.g. `fix/log-va-list-forwarding`, `feature/fps-counter-overlay`).
- There is no `docs/` directory: this file is the architecture reference.
  The unit tests (`tests/`), the consumer games (`tests/consumer/`) and the smoke runs of the AlphaSamples games on the engine are the runtime checks;
  a change to engine logic that can run without a window or GPU should add or extend the unit tests that cover it.

## Workflow

- Work is tracked in GitHub issues, labelled by subsystem (`area: …`, plus `platform: …` for work specific to one OS) and by `priority: high / medium / low`.
  The roadmap tracking issue holds the order of the work, the decisions and the general rules.
  A large issue is split into sub-issues, one per PR.
- One PR per issue or sub-issue, on a `type/short-kebab-description` branch.
  The PR says `Closes #N` (or `Refs #N` for an earlier PR of a split issue) and follows `.github/pull_request_template.md`.
  Keep to the issue's scope, and list anything else found under the PR's "Out of scope".
- Before pushing, `scripts/check.sh` passes (with `--samples <dir>`, and `--demos`, when a change reaches what runs on a GPU: a render path, the runtime, the cook).
  Windows (MSVC) is built only in CI.
- Claude Code: `.claude/settings.json` reformats a C++ file after every edit (`.claude/hooks/format-cpp.sh`) and pre-approves the build and check commands,
  and the `implement-issue` skill (`.claude/skills/implement-issue/`) takes an issue from branch to pull request.

## How to

- **Add a source file or directory:** append the file to its directory's `CMakeLists.txt` (`target_sources(alpha_<module> PRIVATE ...)`, the module the directory belongs to);
  for a new directory, give it its own `CMakeLists.txt` and add `add_subdirectory(...)` to the parent's.
- **Add a project or a sample:** a game's project is the game's own (see `app/CLAUDE.md`);
  a showcase of an engine feature is a project in AlphaSamples (see its `CLAUDE.md`), which the engine's CI smoke-runs on every backend, and an engine test project goes under `tests/fixtures/`.
- **Add a test:** add a `<area>_tests.cpp` under the `tests/` directory of the module it tests (or add `TEST_CASE`s to the file that already covers the area), list it in that directory's `CMakeLists.txt` (`tests/<module>/CMakeLists.txt`, in sorted order, under the feature's `if()` when it needs an optional feature),
  and build and run `alpha_tests`.
  `tests/CLAUDE.md` has the conventions and how a test reaches engine code without a window or GPU.
- **Module-specific recipes** live with their modules: a render pass and a material in `rendering_engine/CLAUDE.md`;
  a component, a script and a system in `runtime/CLAUDE.md`;
  a game module in AlphaSamples' `src/CLAUDE.md`.

## CI

`.github/workflows/ci.yml` runs on every push and pull request to `master`, and on demand (`workflow_dispatch`) on any branch, where a push to `master` does not cancel it:

- **`format`** (Ubuntu)
  — clang-format 18 `--dry-run -Werror` over `core/`, `platform/`, `runtime/`, `assets/`, `rendering_engine/`, `app/`, `tests/`, plus the SPDX-header check over those directories and `shaders/`, `cmake/`, `scripts/`, `CMakeLists.txt` and `.github/workflows/`.
- **`tidy`** (Ubuntu, Clang 18 + libc++) — configures the tree for `compile_commands.json`,
  then runs `run-clang-tidy` (the checks `.clang-tidy` enables, every finding an error) over `core/`, `platform/`, `runtime/`, `assets/`, `rendering_engine/`, `app/`, `tests/`.
- **`build-linux`** (matrix: GCC in Release, Clang + libc++ in Debug)
  — configures (with warnings as errors, like every build job) and builds the default target and `alpha_tests` on both Linux toolchains and runs the unit tests,
  the GCC leg's from an optimised build with link-time optimisation (the one such run on Linux; `tests` runs them from a GCC Debug build).
- **`tests`** (matrix: plain, ASan+UBSan) — builds Debug and runs the unit tests (under the sanitizers in the second entry),
  and (plain entry) cooks the minimal game fixture frozen and checks that it carries the engine's default font and nothing else of the engine's content,
  cooks it and the determinism fixture twice, frozen, from copies at two paths, loose and archived, and fails unless the cooks are the same bytes (`scripts/compare_cook.py`),
  checks the rules of a plugin's manifest, the packaging of a game's downloadable chunks and content patches and the finishing of a web game's package in CMake's script mode, runs the web package server's tests (`tests/scripts/serve_web_tests.py`),
  and checks that each run-time file `alpha_add_game()` copies reaches a directory several executables share through one build command (`tests/cmake/runtime_files_tests.cmake`).
- **`cook-across-systems`** — compares the Release cooks of `tests/fixtures/cook_determinism` the GCC leg of `build-linux`, `build` and `build-macos` upload, Linux against Windows and macOS (`scripts/compare_cook.py --report-only`),
  and lists the files that differ in its summary without failing (`assets/cook.hpp` says which processors may differ across operating systems).
- **`build-shared`** — builds a Debug engine as a shared library (`ALPHAENGINE_SHARED`) with the unit tests and runs them; its build fails on a symbol exported outside the engine's namespaces.
- **`compiler-cache`** (Ubuntu) — builds `alpha_core` with the `debug-ccache` preset against a remote store in a folder and with `debug-sccache` against a Redis server on the runner (the pinned official sccache release), each twice from an empty local cache and build directory, and fails unless the second build of each takes every object from the remote store.
- **`distributed-build`** (Ubuntu) — runs `alpha_build_coordinator` and two `alpha_shaderc --worker`s on one runner, one of them exiting part way through a unit, builds the engine's shader table through them and fails unless it is the same bytes as one built alone, the workers made some of it and the dead worker's unit was offered again; then does the same with two `alpha_cook --worker`s and a cook of `tests/fixtures/cook_determinism`, compared with a local cook by `scripts/compare_cook.py`.
- **`build`** (Windows, matrix: Debug/Development/Release) — installs the Vulkan SDK, builds the default target and `alpha_tests` with MSVC and runs the unit tests.
- **`build-macos`** (arm64 macOS, Apple Clang, matrix: Debug/Development/Release) — installs the LunarG Vulkan SDK (the Vulkan loader and MoltenVK),
  builds the default target and `alpha_tests` with ccache as the compiler cache and warnings as errors, and runs the unit tests.
- **`consumer`** (Linux GCC and Clang, Windows MSVC with Ninja and with the Visual Studio generator, macOS, and Linux GCC finding the checkout through `ALPHAENGINE_BASE` with `find_package(AlphaEngine)`)
  — configures `tests/consumer/` in Release (two more Linux GCC entries in Development, with every feature, against the static and the shared engine,
  and two on Windows (Direct3D 12 on WARP) and macOS (Metal) against the shared engine, which also build the minimal tool on the tools contract and run its unit tests and its executable 60 frames,
  drawing an ImGui window through the overlay renderer, then 60 frames more on the native game's project, whose game modules it skips with a warning),
  with every engine feature (Visual Studio, macOS, and the shared entries on Windows and macOS),
  without physics and audio (Linux GCC, static and shared), without physics, audio and scripting (Linux Clang, which leaves the Lua game out) and on Direct3D 12 alone, without physics, audio and Vulkan (Windows Ninja),
  which adds the engine with `add_subdirectory()` and fails if the engine changed the game's build settings or left out a contract target,
  builds its two games with `alpha_add_game()` (on Linux checking that neither executable, nor the shared engine, links anything of a feature its build leaves out) and runs each for 60 frames at 640x360 with `--fail-on-error` (lavapipe under `xvfb-run` on Linux, Direct3D 12 on WARP on Windows, Metal on macOS), checking that the Lua game's label loaded the engine's built-in font and that the native game's plugin ran its module,
  read its content and resolved its settings section (and, with the shared engine, loaded its module library), failing as well if the build wrote to the engine's `Binaries/`,
  then runs the native game 60 frames more with frame generation through the copy generator (`--frame-generation --frame-generator copy`), failing outside macOS unless its statistics count a generated image presented;
  one entry on each OS (GCC, MSVC with Ninja, Apple Clang) does so against the shared engine (`ALPHAENGINE_SHARED`) and checks that each game's executable loads it.
  It also builds, runs and packages the module game (`tests/consumer/module_game/`) from the same sources in both forms,
  its runner loading the game module libraries with the shared engine and linking them in with the static engine, each package running the same project.
  Then it packages the games with `alpha_package_game()`,
  unpacks each zip outside the build and runs the game from it the same way with an empty engine content directory (the Lua game's font comes from the engine content cooked into its package,
  the native game's plugin content from its own, under the plugin's name), failing on a variant the game's table lacks,
  on a shared entry's package without the shared engine beside the executable and on a package that carries or a run that loads the shader compiler;
  a Release run from the build directory that loads the shader compiler fails as well, on Direct3D 12 as on Vulkan and Metal.
  The Linux GCC Development entry also bakes a copy of the native game's content with `--bake-lighting` on lavapipe, twice with the same seed, fails unless the two lightmaps are the same bytes and the scene file names the new one,
  and runs the baked scene with `--fail-on-error`;
  it then bakes the window-lit room (`tests/fixtures/baked_room`) with the same executable and fails unless the far wall's bounced light and the sphere's light from the irradiance volume make both brighter than in the unbaked run by a margin (`check_room.py`),
  bakes the room lit by a rect light instead (its `area_room.project.json`) and fails unless the ceiling, which the light never reaches,
  and the sphere's underside are brighter baked by a margin (`check_area_room.py`), and runs the area shadow fixture (`tests/fixtures/area_shadow`) with its rect light's shadow and without it,
  failing unless the shadow darkens the floor under the blocker by a stated ratio and leaves the open floor as it was (`check_shadow.py`),
  path traces the white furnace (`tests/fixtures/path_tracer_furnace`) twice through the software hierarchy and once through the hardware ray-tracing scene, failing unless its white sphere is as bright as the uniform sky around it and the rerun is the same bytes (`check_furnace.py`), and the area shadow fixture through both, failing unless the two images agree within a PSNR and SSIM, and the textured fixture (`tests/fixtures/path_tracer_textured`) through both, its maps read through the bindless tables and from the map array, failing unless its albedo and emissive maps show (`check_textured.py`) and the images agree, and the light leak fixture (`tests/fixtures/path_tracer_leak`) through both, failing if light passes through its normal-mapped floor (`check_leak.py`),
  and runs the room with a dynamic irradiance volume (`tests/fixtures/dynamic_gi`), whose sun turns to its window half a second in,
  failing unless the far wall and the sphere, lit by the probes alone, are brighter 30 frames after the turn than before it by a margin and near their settled light (`check_dynamic_gi.py`, which prints the pass's GPU time).
- **`webgpu`** (Linux GCC, Debug and Release) — builds `tests/consumer/` with the WebGPU backend on native Dawn and runs each game 300 frames on it with `--backend webgpu --fail-on-error`, Dawn rendering through Vulkan on lavapipe.
- **`package`** (Linux GCC, Windows MSVC with Ninja, macOS; Debug, Development and Release each)
  — builds the engine alone without LTO, installs its `sdk` component, uploads it as `AlphaEngine-sdk-<os>-<configuration>.tar.gz`, unpacks it elsewhere, moves the engine's checkout and build directory away,
  then builds `tests/consumer/` against the package with `find_package(AlphaEngine)` in the same configuration and runs both games 60 frames with `--fail-on-error`,
  checking that a tools build carries the DXC library beside each.
- **`web`** (Linux, the pinned emsdk; matrix: threaded, single-threaded) — builds the host tools natively (`alpha_shaderc` with the WebGPU backend on native Dawn), the engine and its unit tests with Emscripten (the `web` preset, warnings as errors) and runs the tests under Node,
  then builds `tests/consumer/` for the web with the same host tools, and runs each game 60 frames in headless Chromium, on the null backend and on WebGPU over SwiftShader, with `--fail-on-error` (`scripts/run_web_game.mjs`),
  and drives the web input game (`tests/consumer/web_input/`) with a click, a key, a touch, the pointer lock left and the tab hidden and shown, checking its script's log,
  then packages the games (`alpha_package_game()`, which fails on a package carrying a shader compiler; the threaded leg's with the games' single-threaded builds beside), unpacks them and runs each 60 frames from its folder through `scripts/serve_web.py`, with the headers its `_headers` file names (and the threaded leg's again without the isolation headers, on its single-threaded build),
  the threaded build on a cross-origin-isolated page and the single-threaded one on a page without the headers.
- **`samples`**
  — AlphaSamples' own workflow (`TommyRadan/AlphaSamples/.github/workflows/ci.yml@main`, called with `workflow_call`), run on its `main` with this engine commit in place of the engine its submodule pins: its runner built with GCC, Clang + libc++, MSVC and Apple Clang in each configuration,
  and every sample project smoke-run on lavapipe with validation and synchronization validation (plain and under ASan + UBSan),
  cooked (the `crate` project loose and archived, `streaming`, `lod`), from a moved install, in Release with no shader compiler loaded, on the shared engine, on Direct3D 12 on WARP with the debug layer and on Metal with its validation allowlist,
  failing on a shader variant the runs compiled that neither manifest lists;
  and its `hello_world`, the project a new game starts from,
  copied into an empty directory on its own, built in Release, run, packaged and run again from the unpacked package on Linux, Windows and macOS.
  A change to the engine that breaks a sample, or the path a new game takes, fails here: one that changes what the samples use keeps the old form working (deprecation,
  see `app/CLAUDE.md`) until AlphaSamples has moved to the new one.
