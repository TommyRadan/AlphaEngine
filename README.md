# AlphaEngine

AlphaEngine is a 3D game engine written in C++20.
You can build a game entirely in Lua, write native C++ modules or mix the two.
The engine includes a scene graph with components, real-time rendering, Jolt physics, animation, audio and tools for preparing game content.

This repository builds the engine libraries and command-line tools.
You can [run a small Lua game](#run-an-example-game) from this checkout.
The [sample games](https://github.com/TommyRadan/AlphaSamples) and [editor](https://github.com/TommyRadan/AlphaEditor) have their own repositories.

## Platforms

| Target | Default renderer | Other options |
| --- | --- | --- |
| Windows | Vulkan | Direct3D 12, WebGPU |
| Linux | Vulkan | WebGPU |
| macOS | Metal | Vulkan through MoltenVK, WebGPU |
| Browser | WebGPU | |

Desktop WebGPU uses Dawn and requires `-DALPHAENGINE_WITH_WEBGPU=ON`.
The null backend runs without a window or GPU for headless tests and dedicated servers.
See [build options](cmake/features.cmake) for feature switches and platform restrictions.

## Build and test

Run the commands below from the repository root.
You need Git, CMake 3.25 or newer and a C++20 compiler.
CMake downloads dependencies the first time you configure the project.
Native builds require the Vulkan headers and loader even if you use another renderer.

`Debug` enables assertions and development tools.
`Development` adds optimisation while keeping both.
`Release` is the shipping configuration.
The unit tests run without a display, GPU or audio device.

### Windows

For a fresh Windows 11 installation, run `.\scripts\setup-windows.ps1` in PowerShell with WinGet available.
It installs Git, Visual Studio 2022 C++ Build Tools, CMake, the Vulkan SDK and vcpkg.
Open a new terminal so it picks up the installed tools.

Build and run the tests with Visual Studio 2022.

```powershell
.\scripts\build.ps1 -Toolchain msvc -Configuration Debug
cmake --build build --config Debug --target alpha_tests
.\Binaries\Debug\alpha_tests.exe
```

The [build script](scripts/build.ps1) also supports MSYS2 UCRT64 with Ninja.
When changing generators or moving a checkout, use a fresh directory such as `-BuildDir build-msvc` and pass the same directory to `cmake --build`.

### Linux

On Ubuntu 24.04 with GCC, install the build dependencies and run the Debug preset.

```sh
sudo apt install git cmake ninja-build build-essential libvulkan-dev \
    libx11-dev libxext-dev libxrandr-dev libxcursor-dev libxi-dev \
    libxfixes-dev libxss-dev
cmake --preset debug
cmake --build --preset debug
./Binaries/alpha_tests
```

The [Linux build presets](CMakePresets.json) include the tests.
For Clang with libc++, use `debug-clang` for both commands.

### macOS

Install the Xcode command line tools, CMake, Ninja and the LunarG Vulkan SDK.
Set `VULKAN_SDK` to the SDK's `macOS` directory and add its `bin` directory to `PATH`.

```sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug
cmake --build build
cmake --build build --target alpha_tests
./Binaries/alpha_tests
```

### Web

On Linux, install the native build dependencies and activate Emscripten so `EMSDK` is set.
Run `cmake --preset web` and `cmake --build --preset web`.
The [web build](cmake/web.cmake) uses native tools on the build machine to cook content and compile shaders.
For a complete browser run on Linux, see [verification](AGENTS.md#verification).

## Run an example game

The [Lua example](tests/consumer/lua_game) is a standalone project that builds the engine as a dependency.
With Ninja and a native toolchain, you can build it directly from a fresh checkout.

```sh
cmake -S tests/consumer -B build-consumer -G Ninja -DCMAKE_BUILD_TYPE=Debug
cmake --build build-consumer --target alpha_consumer_lua
./build-consumer/bin/lua_game/alpha_consumer_lua --frames 60
```

You should see a spinning cube and the caption “Consumer Lua game”.
The window closes after 60 frames.
Omit `--frames 60` to keep it open.

To see how the game works, follow `startup_scene` in [project.json](tests/consumer/lua_game/project.json) to the [scene](tests/consumer/lua_game/content/scenes/main.scene.json).
The cube runs [spin.lua](tests/consumer/lua_game/content/scripts/spin.lua) on every update.

## Build your own game

Add AlphaEngine to your project as a subdirectory named `alpha`, for example as a Git submodule.
For a Lua game, put `project.json` and `content/` beside your top-level `CMakeLists.txt`.

```cmake
cmake_minimum_required(VERSION 3.25)
include(alpha/cmake/AlphaEnginePreProject.cmake)
project(MyGame CXX)

add_subdirectory(alpha)
alpha_add_game(MyGame PROJECT project.json FEATURES scripting)
alpha_package_game(MyGame)
```

`alpha_add_game` supplies the entry point, links `AlphaEngine::Engine` and places the project file beside the executable.
`alpha_package_game` adds rules to cook and package the game for distribution.
For C++ modules, see the [native example](tests/consumer/native_game) and the [public headers](app/include/alpha).
The [game build functions](cmake/AlphaEngineGame.cmake) also support plugins, custom entry points and dedicated servers.

To use a prebuilt SDK, install the `sdk` component from a supported top-level engine build.
After a Linux build with the `debug` preset, install it under `build/sdk`.

```sh
cmake --install build --component sdk --prefix "$PWD/build/sdk"
```

Set `CMAKE_PREFIX_PATH` to the installation directory when configuring the game.
The [consumer build](tests/consumer/CMakeLists.txt) shows how to use `find_package(AlphaEngine)` with `CONSUMER_FIND_PACKAGE=ON`.

## Contributing

See the [contributor guide](AGENTS.md) for the module map, coding conventions and checks.
The Linux checks use Python 3, Clang 18, `clang-format-18`, `clang-tidy-18`, `libc++-18-dev` and `libc++abi-18-dev`.
For sample runs on software Vulkan, install `xvfb`, `xauth`, `mesa-vulkan-drivers` and `vulkan-validationlayers`.

## License

[MIT](LICENSE)
