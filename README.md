# AlphaEngine

AlphaEngine is a C++20 3D game engine with a Vulkan renderer, with DirectX 12
and Metal backends planned. It includes a scene graph with components, Jolt
physics, Lua scripting and an audio subsystem; its editor is
[AlphaEditor](https://github.com/TommyRadan/AlphaEditor), a project of
its own built on the engine. It targets Windows and Linux and builds with
CMake, as a framework that games build against.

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

`setup-windows.ps1` installs the build tools, CMake, the Vulkan SDK and vcpkg.
`build.ps1` builds the CMake project in the current directory, so a game's or
a tool's repository, which has the engine as the submodule `alpha\`
(AlphaSamples, AlphaEditor), runs the same scripts from its root as
`.\alpha\scripts\setup-windows.ps1` and `.\alpha\scripts\build.ps1`.
`build.ps1` also takes `-Configuration Release` (the default), `-Configuration
Development` and `-Clean`.

The configurations: **Debug** is unoptimised, with the tools (the CPU
profiler, hot reload, the validation layer) and asserts;
**Development** is optimised with debug information, with the tools and
asserts; **Release** is optimised, with neither, and is what ships.

**Linux**

```
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug
cmake --build build
```

The build writes the engine's libraries and its tools, `alpha_cook` (the
cook step) and `alpha_shaderc` (the build's shader compiler), to
`Binaries/` (`Binaries/<Configuration>/` with the Visual Studio generator).
The engine holds no game: a game is a repository of its own that adds the
engine as a git submodule and builds against it:

```cmake
cmake_minimum_required(VERSION 3.25)
project(MyGame CXX)
add_subdirectory(alpha)
alpha_add_game(MyGame PROJECT project.json CONTENT content SOURCES src/game.cpp)
alpha_package_game(MyGame)
```

`tests/consumer/` holds two minimal games built this way. The showcases,
the native C++ sample and their content are games of the
[AlphaSamples](https://github.com/TommyRadan/AlphaSamples) repository:

```
git clone --recurse-submodules https://github.com/TommyRadan/AlphaSamples
cd AlphaSamples
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug
cmake --build build --target AlphaSamples
./Binaries/AlphaSamples --project projects/skybox
```

A game's executable takes the engine's settings on its command line;
`--help` lists every one.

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
SPDX lines, clang-format and clang-tidy on the changed files, the build and
the unit tests; `scripts/check.sh --samples <AlphaSamples checkout>` also
builds the sample games against this tree and smoke-runs them headlessly on
Mesa's software Vulkan driver with the validation layer. Besides the packages above it needs
`clang-format-18`, `clang-tidy-18`, `libc++-18-dev`, `libc++abi-18-dev`,
`xvfb`, `mesa-vulkan-drivers` and `vulkan-validationlayers`. `scripts/check.sh
--help` lists its options, and `CMakePresets.json` names the Linux build
configurations (`cmake --preset debug`).

`scripts/check.sh --samples <dir> --capture <dir>` also writes a reproducible
screenshot and per-frame statistics of each sample project it runs, and
`scripts/compare_capture.py dir <a> <b>` compares two such captures.

## License

MIT. See [LICENSE](./LICENSE).
