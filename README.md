# AlphaEngine

AlphaEngine is a C++20 3D game engine with a Vulkan renderer, with DirectX 12
and Metal backends planned. It includes a scene graph with components, Jolt
physics, Lua scripting, an audio subsystem, and an editor. It
targets Windows and Linux and builds with CMake.

## Requirements

- A C++20 compiler: MSVC from Visual Studio 2022 or later, GCC 13+, or
  Clang 18+ with libc++. These are what CI builds against.
- CMake 3.22 or newer.
- Ninja on Linux.
- The Vulkan SDK (LunarG) on Windows; on Linux, these development packages:
  `libvulkan-dev libx11-dev libxext-dev libxrandr-dev libxcursor-dev
  libxi-dev libxfixes-dev libxss-dev`.
- Supported platforms: Windows and Linux. macOS is not supported yet (Metal
  is on the roadmap).

## Dependencies

CMake fetches these automatically via `FetchContent`; no system packages are
required for them:

- SDL3 (`release-3.2.0`)
- GLM (`1.0.1`)
- nlohmann/json (`v3.11.3`)
- glslang (`15.0.0`)
- Vulkan Memory Allocator (`v3.4.0`)
- Dear ImGui (`v1.92.8-docking`, Debug and Development builds only)
- ImGuizmo
- Jolt Physics (`v5.6.0`)
- KTX-Software (`v4.4.2`)
- Lua (`v5.4.8`)
- sol2 (`v3.5.0`)
- doctest (`v2.4.12`, the unit tests only)

Vendored under `vendor/`: stb and cgltf.

DXC, the HLSL compiler, comes from the Vulkan SDK where the SDK has it
(the LunarG SDK on Windows and macOS); otherwise CMake downloads a pinned
prebuilt Linux x86-64 release (`v1.8.2505.1`, checked against its SHA-256;
see `cmake/dxc.cmake`).

## Building

**Windows**

```
.\scripts\setup-windows.ps1
.\scripts\build.ps1 -Configuration Debug
```

`build.ps1` also takes `-Configuration Release` (the default), `-Configuration
Development` and `-Clean`.

The configurations: **Debug** is unoptimised, with the tools (the editor
overlay, the CPU profiler, hot reload, the validation layer) and asserts;
**Development** is optimised with debug information, with the tools and
asserts; **Release** is optimised, with neither, and is what ships.

**Linux**

```
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug
cmake --build build
```

The binary is written to `Binaries/` (`Binaries/<Configuration>/` with the
Visual Studio generator). Run it from the repository root:

```
./Binaries/AlphaEngine --help
```

`--help` lists every setting.

With no arguments it runs the default showcase. Each other showcase is a
project under `projects/`, run by naming it:

```
./Binaries/AlphaEngine --project projects/skybox
```

The editor, in a Debug or Development build, opens a project the same way,
paused in edit mode, with a camera of its own (hold the right mouse button
over the view to fly it with the mouse and W/A/S/D/Q/E):

```
./Binaries/AlphaEditor --project projects/crate
```

Unit tests (no window or GPU needed):

```
cmake --build build --target alpha_tests
./Binaries/alpha_tests
```

Formatting and naming checks:

```
./scripts/check-style.ps1
./scripts/check-naming.ps1
```

On Linux, `scripts/check.sh` runs the checks CI runs on a pull request:
SPDX lines, clang-format and clang-tidy on the changed files, the build,
the unit tests, and a headless smoke run on Mesa's software Vulkan driver
with the validation layer. Besides the packages above it needs
`clang-format-18`, `clang-tidy-18`, `libc++-18-dev`, `libc++abi-18-dev`,
`xvfb`, `mesa-vulkan-drivers` and `vulkan-validationlayers`. `scripts/check.sh
--help` lists its options, and `CMakePresets.json` names the Linux build
configurations (`cmake --preset debug`).

`scripts/check.sh --capture <dir>` also writes a reproducible screenshot and
per-frame statistics of each executable it runs, and
`scripts/compare_capture.py dir <a> <b>` compares two such captures.

## License

MIT. See [LICENSE](./LICENSE).
