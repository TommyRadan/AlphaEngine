# Application and public API

`alpha_app` turns a project into a running game.
Start at [the runner](runner/main.cpp) for the executable entry point and [`application::start`](application.cpp) for startup.
Keep scheduling and subsystem ownership in the [runtime](../runtime/CLAUDE.md).

## Starting a project

[Project selection](project_selection.hpp) checks these sources in order.

1. `--project <path>`
2. `ALPHAENGINE_PROJECT`
3. `<executable name>.project.json` beside the executable
4. `project.json` beside the executable
5. The application's default project

Resolve project defaults above the [graphics backend's preset](../rendering_engine/graphics_preset.hpp) and below user settings, environment variables and command-line overrides.
Preserve the source of each value so tools can explain it.
Handle `--help` before opening a window.

Game code offers modules through `app::register_modules`.
The project selects which to run.
[Missing modules](project_modules.hpp) normally prevent startup.
Tools can opt into opening a project without its game code.

## API boundaries

Games include [`<alpha/...>`](include/alpha) through `AlphaEngine::Engine`.
The editor uses `AlphaEngine::tools` to reach internals and registers through `application::add_tool`.
Keep editor-only types out of game headers.

Review new transitive dependencies before editing [the API header list](api_headers.cmake).
The [header check](../cmake/check_api_headers.cmake) rejects both missing and unused entries.
Mark out-of-line symbols needed by games or tools with `ALPHA_API` and check the shared build.

## Stability and deprecation

Each public header's Doxygen `Stability` paragraph covers its `alpha::` names and their members, including any exceptions.
An internal name visible through a transitive include has no stability guarantee.
Patch releases preserve stable and unstable APIs.

- **Stable.** Introduce a replacement in a minor release and mark the old name `ALPHA_DEPRECATED("use <replacement>")`.
  Keep it working through that release.
  Remove it in a later minor or major release.
- **Unstable.** Changes are allowed in minor releases.
  Where practical, retain a deprecated alias for a renamed symbol for one minor release.
- **Experimental.** Names may change or disappear without deprecation in any release.

A header may move to a more stable tier in any release and to a less stable tier only in a major release.
Games can define `ALPHA_NO_DEPRECATION_WARNINGS` during migration.

## Modules and verification

[Module libraries](module_libraries.hpp) are linked into static games or loaded dynamically with the shared engine.
Keep reloadable state in registered fields and release every object that calls module code before unloading it.
See [cross-binary ownership](../core/CLAUDE.md#state-across-binaries).

Test project and API changes in [application tests](../tests/app).
For changes to the build contract, exercise the [consumer games and tool](../tests/consumer) with both static and shared builds.
