# Working on AlphaEngine

Start with the [build instructions](README.md#build-and-test).
Use the table below to find the module that owns the behaviour you want to change.
Each guide points to the relevant code and tests.

## Module map

The [root build](CMakeLists.txt) defines the targets and their links.
The [include checks](cmake/module_includes.cmake) enforce which first-party headers each target can use.

| Guide | Target | Owns | Direct engine dependencies |
| --- | --- | --- | --- |
| [Core](core/CLAUDE.md) | `alpha_core` | Math, jobs, events, settings, VFS, mixer, transport | None |
| [Platform](platform/CLAUDE.md) | `alpha_platform` | SDL, window, input events, audio device, OS integration | Core |
| [Assets](assets/CLAUDE.md) | `alpha_assets` | CPU formats, import, asset database and cooking | Core |
| [GPU](rendering_engine/gpu/CLAUDE.md) | `alpha_rhi` | Graphics interface, backends and shader compilation | Core, shaders |
| [Renderer](rendering_engine/CLAUDE.md) | `alpha_render` | Render world, resources, materials and passes | Core, GPU, assets |
| [Runtime](runtime/CLAUDE.md) | `alpha_world` | Engine lifetime, scenes, simulation, scheduling and extraction | Core, platform, assets, renderer |
| [Application](app/CLAUDE.md) | `alpha_app` | Projects, game modules, main loop and public API | Runtime |
| [Shaders](shaders/CLAUDE.md) | `shader_registry` | Embedded HLSL sources and generated bindings | None |
| [Tests](tests/CLAUDE.md) | `alpha_tests` | Device-independent doctest cases and fixtures | Runtime, application |

To follow a frame, start with the [application loop](app/application.cpp) and step into [`runtime::engine::tick`](runtime/engine.cpp).
After simulation, the runtime copies the scene data needed for drawing into render proxies.
The renderer reads those proxies and submits work through the GPU interface.
Keep scene traversal out of the renderer and platform details out of graphics code.

Games include `<alpha/...>` and link through `AlphaEngine::Engine`.
The editor uses the broader `AlphaEngine::tools` contract.
[AlphaSamples](https://github.com/TommyRadan/AlphaSamples) owns showcases and [AlphaEditor](https://github.com/TommyRadan/AlphaEditor) owns editor panels.
Each repository pins the engine separately.

## Making changes

- Check the existing helpers, tests and data definitions before adding new ones.
  Keep mechanical refactoring separate from behaviour changes.
- Use explicit source lists in the owning `CMakeLists.txt`.
  Add new directories with `add_subdirectory` and keep optional code and tests under matching [feature switches](cmake/features.cmake).
- Keep GLM inside `core/math/`.
  Use `core::math` elsewhere.
- Use `snake_case` for identifiers, `UPPER_CASE` for macros and `CamelCase` for template parameters.
  Follow [.clang-format](.clang-format) and [.clang-tidy](.clang-tidy).
- Use [`LOG_*`](core/log.hpp) for engine diagnostics.
  Define `LOG_CATEGORY` before the first include when selecting a category.
  Keep per-frame and per-draw messages at trace level.
  `LOG_FTL` flushes the log and returns, so the caller must handle termination.
- For a change to an exported type or function, check [API stability](app/CLAUDE.md#stability-and-deprecation), [state across binaries](core/CLAUDE.md#state-across-binaries) and the shared build.
- Add or extend a unit test for logic that can run without a device.
  Preserve behaviour during refactors and identify the test or capture that demonstrates it.

Start new source, shader, build, script and workflow files with the following lines and a blank line.
Use the language's comment marker and keep any shebang first.

```cpp
// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic
```

## Comments and documentation

Prefer names and control flow that make the operation clear.
Keep comments for non-obvious constraints such as lifetimes, thread ownership, coordinate conventions and compatibility.
Use Doxygen for API contracts.
Keep implementation history and issue references in Git and PRs.

Keep module guides focused on boundaries, invariants and entry points.
Link to the owning header, build file or test for details.
Update a guide when its instructions or constraints change.
Use one sentence per line in Markdown.

## Verification

Run the relevant checks from the engine root.
For a focused test, build `alpha_tests` and pass a doctest filter such as `--test-case="scheduler:*"` to the executable.
See [tests](tests/CLAUDE.md) for fixtures and integration checks.

Before pushing, run the Linux [check script](scripts/check.sh).
Use the command that covers the change.

| Change | Command |
| --- | --- |
| Engine work | `./scripts/check.sh` |
| Broad changes | `./scripts/check.sh --all` |
| Rendering, runtime, cook or showcases | `./scripts/check.sh --samples ../AlphaSamples --demos` |
| Web | `./scripts/check.sh --web` with an activated emsdk, Node and Playwright Chromium |

The default run checks changed files for SPDX, formatting and static analysis, then verifies the build, tests, cooking and packaging.
`--all` extends file checks to the tree.
`--samples` points to an AlphaSamples checkout and enables smoke runs against this engine.
`--demos` expands those runs to all showcases and cooked examples.
See `./scripts/check.sh --help` for flags.

## Continuous integration

The [PR workflow](.github/workflows/checks.yml) validates local Markdown links on every PR.
If only Markdown changed, no build runs.
Other changes run formatting, licence and packaging checks, Linux Debug tests and a Windows Debug build with tests.
[Platform paths](scripts/ci_scope.sh) select additional macOS, browser and desktop WebGPU jobs.
Wait for the combined `PR checks` result before merging.

[Full CI](.github/workflows/ci.yml) runs nightly at 02:17 UTC, when a release is published and on manual dispatch.
Run it from the Actions tab on your branch when a change needs the full matrix before merge.

## Rendering comparisons

For rendering changes, keep the sample checkout, device and settings the same for both runs.
Capture the base revision first.

```sh
./scripts/check.sh --samples ../AlphaSamples --demos --capture ../before
```

On the branch, capture again, compare the results and inspect the images.

```sh
./scripts/check.sh --samples ../AlphaSamples --demos --capture ../after
python3 scripts/compare_capture.py dir ../before ../after
```

## Contributions

For issue work, check the parent, roadmap decisions and existing PRs.
Keep one PR per issue or sub-issue, using `Refs #N` for intermediate PRs and `Closes #N` for the final one.
Use a fresh `type/short-kebab-description` branch from `origin/master` for new work.

Use Conventional Commit subjects with a lowercase imperative, such as `docs: clarify the game build`.
Wrap explanatory bodies at 72 columns and omit attribution trailers.
Each commit must build independently because merges use rebase.
Follow the [PR template](.github/pull_request_template.md) and report the checks run, results and any gaps.
