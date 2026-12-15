# `app`

This file holds the detail of the application layer; the root `CLAUDE.md` has the build and checks, the module map, the dependency rules, the conventions and the workflow every change follows.

The application layer, in namespace `app`, a module of its own above `runtime`: the engine as a process.
`app::application` (`app/application.hpp`) is what an executable's `main` constructs and runs — `app/runner/main.cpp`,
the runner's entry point (`alpha_runner`, which `alpha_add_game()` links into a game's executable; see `cmake/AlphaEngineGame.cmake`), is those lines, with a call to `app::register_modules(application)`, the game's entry point, which offers the game's modules to the application's `runtime::game_module_registry` (`application::modules()`; `alpha_add_game()` writes an empty one for a game with no native code).
Its constructor adds the platform's log sinks, initialises the log and installs the crash hook;
`run()` picks the project (`app::select_project`, `app/project_selection.hpp`: `--project <path>`, which `app::split_project_option` takes out of the command line before the settings see it,
then `ALPHAENGINE_PROJECT`, then `<executable name>.project.json` beside the executable, its own, then `project.json` there, then a project the executable set with `set_default_project`),
resolves the settings with the project's layers under the user's (`--help` is answered here, before any window),
and for a dedicated server (`application::run_as_server`, which the `app::register_plugins` of an `alpha_add_game(... SERVER)` executable calls) puts the engine on the null graphics backend whatever they name, so it runs headless (`runtime::engine::is_headless`),
loads the project's game module libraries (`app/module_libraries.hpp`: each one linked into the executable under its name, as the static engine builds them (`app/linked_module_libraries.hpp`),
or else a shared library whose C entry point, `alpha_module_entry`, returns a descriptor — the engine version and build ID it was built against, its name and its registration function,
`runtime/game_module_library.hpp`, which game code defines with `ALPHA_GAME_MODULE_LIBRARY(name)` in `<alpha/module.hpp>` — refusing one built against another engine version,
toolset or configuration with the reason, and having the rest offer their modules to `application::modules()`),
checks that the game offered every game module the project names (`app::resolve_project_modules`, `app/project_modules.hpp`: a project naming one the executable lacks does not start,
unless the executable opted in with `application::allow_missing_modules` — an editor, which opens a game's project to edit its scenes, content and settings without holding its code
— which skips each with a warning naming it and the modules the executable has, starts with the project's other modules and tells the tools, `runtime::project_info::skipped_modules`),
makes the tools the executable registered (`application::add_tool`, a factory per tool, called in order;
a factory that cannot make its tool in this build throws, and the application does not start) and constructs the `runtime::engine` with them (`runtime/tool.hpp`),
handing it the project it picked (`app::make_project_info`, `engine::set_project`) so every tool reads it from `tool_context::project` and none resolves it again,
and the record `core::load_settings` kept of which layer gave each setting its value (`engine::set_settings_sources`, read through `tool_context::settings_sources`),
brings it up,
loads the project's startup scene,
installs the project's game modules into the persistent scene in the project's order,
runs the frame loop until a quit is requested
(`run()` is `start()`, `frame()` until it returns false, then `stop()`, which a host that owns the frame loop, a browser page, calls itself)
— in a tools build reloading, between two frames, a module library that was rebuilt or every one on the reload key (`modules.hot_reload`, `modules.reload_key` in `runtime::module_settings`) or on a tool's request (`runtime::reload_module_libraries`, honoured whether or not `modules.hot_reload` is on, since a tools build loads every library from a copy),
which also loads each library the project names that start-up skipped (an executable that allows missing modules starts a project whose library is not built yet) and exists by then,
installs the project's skipped game modules it brings into the persistent scene, in the project's order, and tells the tools (`runtime::project_info::skipped_modules` and `skipped_module_libraries`, `runtime::game_modules_installed`; see `app/module_libraries.hpp`)
— and takes everything down again, the module libraries last, once the engine and its scenes are gone (each library's modules withdrawn and the types it registered unregistered before it is closed);
a failure at any point is logged,
shown in a message box once the window exists, if the run is attended, and turned into a failing exit code, as is any `[FTL]` line, or with `--fail-on-error` any `[ERR]` line,
or a lightmap bake the run asked for that failed (`--bake-lighting <dir>`, a diagnostics setting beside `--screenshot`: right after the project is installed, before the first frame, the engine bakes the startup scene's lightmaps and irradiance volumes into `<dir>` under the content root once its assets are resident (`runtime::engine::bake_lighting`, with `runtime::bake_lighting`), `--bake-lighting-resolution`, `--bake-lighting-samples` and `--bake-lighting-seed` giving the lightmaps' size,
the paths per texel and the seed,
writes only the lightmap and volume fields into the scene's file as read again from disk (`runtime::write_baked_lightmaps`), and the run ends there, never entering the frame loop, nor baking on the failure path).
Whether the run is attended is decided once, before the engine comes up (`app::may_show_message_box`, `app/message_box.hpp`): a message box blocks the process until someone dismisses it,
so a run with a frame limit (`--frames`), with `--fail-on-error` or marked unattended (`diagnostics.unattended`: `--unattended`, `ALPHAENGINE_UNATTENDED`)
— a smoke run under `xvfb-run`, a CI job, a tool running a project — shows none, and reports the failure through the log and its exit code alone.
`app::project` (`app/project.hpp`) is a project file read by `app::read_project`: a JSON object with

- `format` (`"alphaengine.project"`),
- `version` (1),
- `name`,
- `content_root` (relative to the file's directory, `content` beside it by default; a directory, or a `.apak` archive of cooked content, `core/vfs/archive.hpp`),
- an optional `startup_scene` (a scene file under the content root, by GUID or by path),
- `modules` (the game modules to install, by name, in order; none by default, for a project that is its startup scene and its scripts),
- `module_libraries` (the game module libraries to load first, whose modules join the executable's own: a bare name is `<name>.dll` / `.so` / `.dylib` beside the executable,
  then beside the project file; see below),
- `plugin_content` (the content directory of each plugin by plugin name, which the engine mounts read-only under the VFS prefix of the plugin's name, `<name>:/<path>`, and lists in its asset database,
  in place of one the executable registered under the same name: `alpha_add_game()` writes it into the project the packaging cooks, never into a game's source project,
  and the cook puts the plugins' content under `<name>/` in the cooked content root and leaves the key out of the cooked project),
- `chunks` (the content's parts besides the base one, which the cook writes one content root each: `assets/content_chunks.hpp`),
- `content_version` (the content's version, letters, digits, `.`, `_` and `-`, which the cook records in its release manifest and every asset manifest, `assets/release_manifest.hpp`, a content patch is named by, and the engine reports, patched: `runtime/content_chunks.hpp`),
- `settings` (defaults in the shape of `settings.json`).

`app::project_settings_layers` turns a project into the settings layers `core::load_settings` applies between the compiled defaults and the user's `settings.json`: the content root becomes the default of `content.root`,
so the engine mounts it;
the user's `content.root`, `ALPHAENGINE_CONTENT_ROOT` and `--content-root` still override it, and without either the engine mounts the `content` directory beside the executable.
A game keeps its project beside its `CMakeLists.txt` and names it to `alpha_add_game(... PROJECT)`, which writes a copy beside the executable with its content root spelled out,
so the built executable runs it with no arguments.
The engine's own projects are its test games, `tests/consumer/lua_game` and `tests/consumer/native_game`, and the smoke-run fixture `tests/fixtures/minimal_game`;
the showcases (one project each, sharing one content root, all run by one runner game with every native sample module) are AlphaSamples' (`https://github.com/TommyRadan/AlphaSamples`).

The engine has no editor and links no tool.
The tools are the executables' to choose: the game's runner, `app/runner/main.cpp` (`alpha_runner`), registers none, and a tool's executable — the editor's,
AlphaEditor (github.com/TommyRadan/AlphaEditor), a repository of its own — has a `main` of its own (`alpha_add_game(... NO_MAIN)`) that registers the tool with `application::add_tool` and,
to open a project whose game modules it does not hold, calls `application::allow_missing_modules`.
A tool compiles against the **tools API**, `alpha_tools_api` (`app/CMakeLists.txt`): the public API and every engine header by its path from the source root,
since a tool reads and edits what the public API keeps from game code (the renderer and its views, the type registry, the serializer, the GPU device);
the tool interface itself, `runtime/tool.hpp`, is part of it and not of `<alpha/...>`, so game code never sees it.
A tool outside the engine's build links it as `AlphaEngine::tools`, with Dear ImGui and ImGuizmo as `AlphaEngine::imgui` (the tools configurations only),
reads the tools gate from the `ALPHAENGINE_TOOLS_ENABLED` property of either contract target, and defines its executable with `alpha_add_game(... NO_MAIN)`, whose `main` registers the tool;
the tools API carries C++20, libc++ under Clang and the sanitizers,
so a target linking it alone (the tool's unit tests, which register no shader table and compile at run time) compiles and links as the engine does.
It links the engine as a game does, the static modules or the shared engine, which exports what a tool calls of the engine's internals besides the public API (`ALPHA_API`, see the root `CLAUDE.md`).
`cmake/AlphaEngineGame.cmake` describes the contract, and `tests/consumer/tool/` is a minimal tool built on it.

The module also holds the **public API** game code includes: `app/include/alpha/`, on `alpha_app`'s public include path, so `#include <alpha/scene.hpp>`.
Each header gathers the engine headers of one area:

- `alpha/application.hpp`
- `alpha/assets.hpp`
- `alpha/audio.hpp`
- `alpha/components.hpp`
- `alpha/config.hpp` (the engine features the build has, written by `cmake/features.cmake`)
- `alpha/crowd.hpp`
- `alpha/debug_draw.hpp`
- `alpha/deprecated.hpp`
- `alpha/gameplay.hpp`
- `alpha/input.hpp`
- `alpha/localization.hpp`
- `alpha/log.hpp`
- `alpha/math.hpp`
- `alpha/module.hpp` (`GAME_MODULE(name)`)
- `alpha/physics.hpp`
- `alpha/render_passes.hpp`
- `alpha/rendering.hpp`
- `alpha/save.hpp`
- `alpha/scene.hpp`
- `alpha/scripting.hpp`
- `alpha/ui.hpp`
- `alpha/version.hpp`

`alpha/alpha.hpp` includes them all, `alpha/physics.hpp`, `alpha/audio.hpp` and `alpha/scripting.hpp` only when the build has their feature (`ALPHA_WITH_PHYSICS`, ...; each is an `#error` without it).
Game code compiles against `alpha_api`, the include path of the API alone: these headers and, for each engine header they reach (`app/api_headers.cmake`), a forwarding header the build generates;
the source root is private to the engine's own targets, so any other engine header does not compile in game code,
and a game's sources are held to the `<alpha/...>` headers by the include check `alpha_add_game()` adds as well.
An engine header becomes part of the API when one of these headers includes it, directly or through another engine header,
and the change adds it to `app/api_headers.cmake`: the build checks the list against the headers before `alpha_app` compiles (`cmake/check_api_headers.cmake`) and fails on a header the API reaches that the list lacks or on an entry nothing reaches.
What those headers declare is what the shared engine (`ALPHAENGINE_SHARED`) exports: each declaration of theirs that the engine defines out of line carries `ALPHA_API` (see the root `CLAUDE.md` and `cmake/shared_engine.cmake`),
and with the shared engine `alpha_api` links the library, which carries the modules' usage requirements, in place of `alpha_app`.

The API's names are in namespace `alpha`: each `<alpha/...>` header declares the types,
functions and namespaces of its area there as using-declarations and namespace aliases of the engine's own (`alpha::node` is `runtime::node`, `alpha::gpu` is `rendering_engine::gpu`), so game code, the engine and the Lua bindings share one set of types.
A member of an aliased type is part of the API; an engine name reached through the headers that has no `alpha::` alias is not, and may change in any release.
The game's entry point keeps its engine name, `app::register_modules`, which the game defines (`alpha::register_modules` names the same function).
`<alpha/version.hpp>` is written at configure time from `app/version.hpp.in` and the root `project()`'s `VERSION` (`ALPHA_VERSION_MAJOR` / `_MINOR` / `_PATCH`, `ALPHA_VERSION_STRING`,
`ALPHA_VERSION_AT_LEAST(x, y, z)`, `alpha::engine_version`), into an include directory of its own that `alpha_app` makes public;
a game's build asks for a minimum with `alpha_add_game(... MIN_VERSION <min>)` (`cmake/AlphaEngineGame.cmake`) or `alpha_require_engine_version(<min>)` (`cmake/engine_version.cmake`),
either of which fails the configure on an older engine.

### Stability and deprecation

Each `<alpha/...>` header states its tier in a doxygen `@par Stability` paragraph, which covers the `alpha::` names it declares and their members:

- **stable** — `application`, `module`, `math`, `log`, `version`, `config`, `deprecated`: within a major version, a change goes only through deprecation;
- **unstable**
  — `scene`, `components`, `physics`, `audio`, `input`, `assets`, `rendering`, `ui`, `localization`, `ai`, `gameplay`, `debug_draw`, `scripting`, `settings` (and `application::add_settings`, which returns its section, and `application::add_plugin_content`): may change in a minor release;
- **experimental** — `render_passes` (and the `alpha::gpu` objects it builds), `save` and `crowd`: may change or go away in any release, without deprecation.

A patch release changes no API.
To remove or rename a stable name,
mark the old one `ALPHA_DEPRECATED("use <replacement>")` (`core/deprecated.hpp`, which an engine header the API reaches uses as well; through `<alpha/deprecated.hpp>` for game code) in a minor release and keep it working through that release;
it is removed in a later minor release at the earliest, or a major one.
An unstable name that is renamed keeps its old name as a deprecated alias for one minor release where that is cheap.
A game that cannot move yet defines `ALPHA_NO_DEPRECATION_WARNINGS`.
A header moves to a stabler tier in any release, by a change to its Stability paragraph, and to a less stable one only in a major release.

### Settings of a game's own

A game module or a plugin adds a settings section of its own with `application::add_settings(<section>)` (`app/game_settings.hpp`, `<alpha/settings.hpp>`, unstable) before `run()`, from `app::register_modules` or a plugin's registration function,
describing each field of a struct it owns (`add_flag`, `add_count`, `add_number`, `add_text`, each `.with_env("ALPHAENGINE_<SECTION>_<KEY>")`, `.with_cli("--<section>-<key>")`, `.with_help(...)`).
It is a facade over `core::settings_registry`: `run()` registers the game's sections after the engine's and resolves them with them,
through the same layers (the compiled default, the project's `settings`, `settings.json`, the environment, the command line) and into `--help`.
A section named as an engine section or one added already, a field with another field's environment variable or flag, and a flag without `--` are refused, and `run()` logs each and does not start;
a section added once `run()` has resolved the settings throws `std::logic_error`.

### Plugins

A game names its plugins in `alpha_add_game(... PLUGINS <name>...)` (`cmake/plugins.cmake` has the manifest, the search order and `alpha_add_plugin()`).
For each game, `alpha_add_game()` writes `app::register_plugins`, which calls the registration function of each plugin that has one (`alpha_add_plugin(... REGISTER)`),
so a plugin offers its game modules and settings sections without the game's own code naming them;
the runner's `main` calls it right after `app::register_modules`,
and **an executable with a `main` of its own (`NO_MAIN`), a tool such as AlphaEditor, must call `app::register_plugins(application)` itself** after `register_modules`,
or its plugins' modules and settings are never offered.
The game's project still names the modules to install.
`app::register_plugins` also hands the application the content directory of each plugin that has one (`application::add_plugin_content`),
which `run()` mounts under the plugin's name whichever project the executable runs (`--project` included), when the directory exists.
A package reads the plugin's cooked copy: the cook put the content under `<name>/` in its content root,
where an unprefixed `<name>/<path>` overrides the prefixed mount and a cooked asset database lists the plugin's assets from its manifest without scanning the mounted directory,
so the absolute source path compiled into the executable is harmless there: on the build machine it mounts a directory whose files the cooked copy overrides,
and anywhere else it does not exist and is skipped.
A plugin's game module library (`MODULE_LIBRARY`) is added to the `module_libraries` of the project beside the built executable (by its path with the shared engine, by its name with the static engine,
which links it in) and of the packaged project, by its name, and with the shared engine installed beside the packaged executable.

### Audio middleware

A plugin offers an audio middleware (`runtime::audio_middleware`, `runtime/audio_middleware.hpp`: FMOD Studio,
Wwise) by name with `application::add_audio_middleware(<name>, <factory>)` from its registration function;
`run()` makes the one the settings name (`audio_middleware.name`) and hands it to the engine before `init` (`engine::set_audio_middleware`),
so one executable may carry several and each project choose;
a name no plugin offers, or a factory that throws, plays through the engine's mixer with a warning.
The middleware lives in the executable, never in a game module library.

## How to

- **Add a project:** a game's `project.json`, beside its `CMakeLists.txt`, names the startup scene, the game modules to run and, relative to itself, the content root,
  and `alpha_add_game(... PROJECT project.json)` makes it the executable's;
  another project runs with `<game> --project <dir>`.
  A showcase of an engine feature is a project in AlphaSamples, which the engine's CI smoke-runs;
  an engine test project goes under `tests/fixtures/` (the unit tests read every project there and under `tests/consumer/`).
- **Give a game an executable of its own:** `alpha_add_game(<name> PROJECT <project.json> SOURCES ...)` in the game's `CMakeLists.txt`,
  after it adds the engine (`cmake/AlphaEngineGame.cmake` has the options), with the game's modules and its `app::register_modules`,
  which adds them (see `tests/consumer/native_game/`, or AlphaSamples' `src/CLAUDE.md`), among the sources, or no sources for a game of scenes and Lua alone.
  A game that needs a `main` of its own passes `NO_MAIN` and writes one that constructs an `alpha::application`, calls `app::register_modules` on it and returns `run()`;
  `set_default_project` gives it a project to run when nothing names one, and it calls `app::register_plugins` after `app::register_modules`, as the runner does.
- **Run a game's modules from a module library:** `alpha_add_game_module(<name> SOURCES ...)` builds the game's modules and one `ALPHA_GAME_MODULE_LIBRARY(<name>) { register_<module>_module(registry); ... }` block (`<alpha/module.hpp>`),
  and `alpha_add_game(<runner> MODULE_LIBRARIES <name>)` names it;
  a project that lists `"module_libraries": ["<name>"]` has the application offer its modules before it installs the project's `modules` (`tests/consumer/module_game/` is one).
  With the shared engine (`ALPHAENGINE_SHARED`) the library is `<name>.dll` / `.so` / `.dylib`,
  which the application loads from beside the executable or the project file, so any runner, `alpha_add_game(<runner>)` with no sources among them, or an editor runs them;
  it must be built against the same engine version, with the engine's toolset and configuration, or the application refuses it with the reason.
  With the static engine the same call builds objects the runner links in: the code `alpha_add_game()` writes links the library's entry point (`alpha_module_entry_<name>`, which `ALPHA_GAME_MODULE_LIBRARY_ENTRY` names to the block) under `<name>` as the program starts (`app/linked_module_libraries.hpp`),
  and `module_libraries::load_project` finds a linked library by its name before it looks for a file, checks it and has it offer its modules as a loaded one does;
  a linked library is never reloaded.
  The game's CMakeLists.txt and project are the same for both;
  `alpha_package_game()` installs the module libraries beside the executable with the shared engine, and nothing for them with the static one.
  With the shared engine, in a tools build, rebuilding the library while the game runs reloads it: the objects of its types keep their registered fields across the reload,
  so a module keeps its state in the fields of its registered components and behaviours, and its systems, listeners and render passes in what they own,
  which let them go as they are taken out and take them again as they come back.
  A reload that finds the old build's code still held elsewhere (an event listener, a system, a render pass, a screen-reader bridge, a material or a mesh source, or a shared material whose `std::shared_ptr` its code made; `runtime::code_left_in_image`) is refused: the old build stays loaded and running,
  and the log says what held it.
  A module takes shared materials from the engine (`material_library::create_shared_material`),
  and makes engine objects with virtual functions (a light, a camera, a UI element, a mesh source) through their `create()` factories,
  which construct them in the engine: one its own code constructed (`std::make_unique`) may point to the library's copy of its virtual table, as a light does on MSVC, and that refuses the reload too.
  A module must not hand a mesh component a plain `material*` its own objects own: the reload takes those objects out with the material, leaving the mesh a dangling pointer it cannot see.
