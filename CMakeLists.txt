# SPDX-License-Identifier: MIT
# Copyright (c) 2015-2026 Tomislav Radanovic

# CMake 3.25 is the oldest the engine builds with: it has
# PROJECT_IS_TOP_LEVEL, FetchContent's SYSTEM and FIND_PACKAGE_ARGS, and
# policy CMP0141, which lets the MSVC debug-information format be chosen
# through CMAKE_MSVC_DEBUG_INFORMATION_FORMAT (CI sets it to Embedded /
# /Z7, since a compiler cache cannot key /Zi's shared PDB per object
# file).
cmake_minimum_required(VERSION 3.25)

# CMAKE_POLICY_DEFAULT_CMP0141 carries CMP0141 into every FetchContent'd
# dependency's own project() call, whose cmake_minimum_required() would
# otherwise leave it unset for that dependency's targets.
set(CMAKE_POLICY_DEFAULT_CMP0141 NEW)

# The C runtime on MSVC is the DLL one (/MD, /MDd in Debug) in every
# binary: the engine, its fetched libraries, a game and a game module. A
# block of memory one binary allocates and another frees (a component a
# module adds to a scene the engine destroys, a string the engine returns
# to a module) then goes back to the heap it came from, which a static
# runtime (/MT) would give each binary of its own. CMP0091, carried into
# every dependency as CMP0141 is, makes each one honour the setting; a
# game that chose a static runtime fails here rather than at link time.
set(CMAKE_POLICY_DEFAULT_CMP0091 NEW)
set(ALPHAENGINE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL")
if(DEFINED CMAKE_MSVC_RUNTIME_LIBRARY AND NOT CMAKE_MSVC_RUNTIME_LIBRARY MATCHES "DLL$")
    message(FATAL_ERROR
        "AlphaEngine needs the DLL C runtime (/MD); CMAKE_MSVC_RUNTIME_LIBRARY is "
        "'${CMAKE_MSVC_RUNTIME_LIBRARY}'")
endif()
set(CMAKE_MSVC_RUNTIME_LIBRARY "${ALPHAENGINE_MSVC_RUNTIME_LIBRARY}")

# The settings that take effect only before the top-level project() call
# (the Development configuration of a multi-config generator, the oldest
# macOS the build runs on), which a game includes the same file for before
# its own project() (see cmake/AlphaEnginePreProject.cmake).
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    include(${CMAKE_CURRENT_SOURCE_DIR}/cmake/AlphaEnginePreProject.cmake)
endif()

# The engine's version, major.minor.patch: the version of the public API
# (<alpha/version.hpp>, cmake/engine_version.cmake) and of the package.
project(AlphaEngine VERSION 0.1.0 LANGUAGES C CXX)

# The engine builds as the top-level project or as a subproject of a game,
# which adds it with add_subdirectory() (a git submodule, say) and defines
# its executable with alpha_add_game() (cmake/AlphaEngineGame.cmake):
#
#   cmake_minimum_required(VERSION 3.25)
#   project(MyGame CXX)
#   add_subdirectory(alpha)
#   alpha_add_game(MyGame
#       PROJECT project.json
#       CONTENT content
#       SOURCES src/modules.cpp)   # defines app::register_modules
#
# alpha_add_game() links AlphaEngine::Engine and the engine's main() (or,
# with NO_MAIN, leaves main() to the game's sources).
#
# The settings that belong to whichever project is on top - the default
# build type, the configurations of a multi-config generator, the output
# directory Binaries/, link-time optimisation of the engine's libraries,
# the install rules and the package - apply only when the engine is the
# top-level project (PROJECT_IS_TOP_LEVEL); everything else the engine
# sets is scoped to its own directories and targets. tests/consumer/ is a
# minimal game built this way: two games, one of scenes and Lua scripts
# alone and one with native code.
#
# The targets a game uses are namespaced, and those names are the
# contract; the module libraries behind them (alpha_core, ...) are not:
#
#   AlphaEngine::Engine   the public API (<alpha/...>) and everything it
#                         needs to link, the precompiled shader variants
#                         among it: the engine's static libraries, or with
#                         ALPHAENGINE_SHARED the one shared library
#   AlphaEngine::cook     alpha_cook, the cook step's tool
#   AlphaEngine::shaderc  alpha_shaderc, the build's shader compiler
#   AlphaEngine::tools    the tools API, which a tool (an editor) builds
#                         against: every engine header, with the static
#                         modules or the shared engine
#   AlphaEngine::imgui    Dear ImGui and ImGuizmo, in the tools
#                         configurations only
#
# with alpha_add_game(), alpha_require_engine_version(),
# alpha_target_settings() and alpha_windows_manifest() as the functions;
# cmake/AlphaEngineGame.cmake describes them all.
#
# ALPHAENGINE_BUILD_TESTS (the unit tests, alpha_tests) is on by default
# only at the top level. The engine defines no game of its own: the
# showcases and the native sample are games in the AlphaSamples
# repository, built on the engine as any game is.
option(ALPHAENGINE_BUILD_TESTS "Build the unit tests (alpha_tests)" ${PROJECT_IS_TOP_LEVEL})
# ALPHAENGINE_SHARED builds the engine as one shared library
# (AlphaEngine.dll, libAlphaEngine.so, libAlphaEngine.dylib) that
# AlphaEngine::Engine, and so a game's executable, links in place of the
# static modules; see cmake/shared_engine.cmake.
option(ALPHAENGINE_SHARED "Build the engine as one shared library that games link" OFF)

# The optional features (physics, audio, scripting, networking, each GPU
# backend, the tools): ALPHAENGINE_WITH_<FEATURE>, every one on by default where the
# platform has it (see cmake/features.cmake).
include(${PROJECT_SOURCE_DIR}/cmake/features.cmake)

# ImGui's Metal backend, which the Metal backend's overlay draws through,
# is Objective-C++; nothing of the engine's own is.
if(APPLE)
    enable_language(OBJCXX)
endif()

# The build configurations:
#
#   Debug        unoptimised (-O0, /Od), with the tools and asserts
#   Development  optimised with debug information (RelWithDebInfo's flags
#                without NDEBUG), with the tools and asserts
#   Release      optimised, with neither (NDEBUG); what gets shipped
#
# RelWithDebInfo and MinSizeRel stay available with CMake's own flags and,
# like Release, without the tools. Development's compiler and linker flags
# are RelWithDebInfo's with the NDEBUG definition taken out, so assert()
# and the asserts of the fetched libraries that key on NDEBUG stay on; a
# multi-config generator (Visual Studio, Ninja Multi-Config) lists it
# among its configurations, and an imported target with no Development
# variant resolves to its RelWithDebInfo, then its Release one (see
# cmake/development_configuration.cmake).
#
# The configurations and the default build type (Debug) are the top-level
# project's to choose. A game that adds the engine keeps its own: it
# builds Development with CMAKE_BUILD_TYPE=Development on a single-config
# generator, and on a multi-config one by including
# cmake/AlphaEnginePreProject.cmake before its project(), as the
# top-level build does, by listing Development in its
# CMAKE_CONFIGURATION_TYPES, or by turning
# ALPHAENGINE_DEVELOPMENT_CONFIGURATION on, which adds it to the list.
option(ALPHAENGINE_DEVELOPMENT_CONFIGURATION
    "Add the Development configuration to a multi-config generator's configurations" ${PROJECT_IS_TOP_LEVEL})
get_property(ALPHAENGINE_MULTI_CONFIG GLOBAL PROPERTY GENERATOR_IS_MULTI_CONFIG)
if(ALPHAENGINE_MULTI_CONFIG)
    if(ALPHAENGINE_DEVELOPMENT_CONFIGURATION AND NOT "Development" IN_LIST CMAKE_CONFIGURATION_TYPES)
        list(APPEND CMAKE_CONFIGURATION_TYPES Development)
        set(CMAKE_CONFIGURATION_TYPES "${CMAKE_CONFIGURATION_TYPES}" CACHE STRING
            "The configurations a multi-config generator builds" FORCE)
    endif()
elseif(NOT CMAKE_BUILD_TYPE AND PROJECT_IS_TOP_LEVEL)
    set(CMAKE_BUILD_TYPE Debug)
endif()
include(${PROJECT_SOURCE_DIR}/cmake/development_configuration.cmake)
# MSVC's debug information: CMake's default gives Debug and RelWithDebInfo
# a program database (/Zi) and Development nothing, so Development is
# added to it here; a value given on the command line (CI's Embedded, /Z7)
# applies to every configuration as it is.
if(NOT DEFINED CMAKE_MSVC_DEBUG_INFORMATION_FORMAT)
    set(CMAKE_MSVC_DEBUG_INFORMATION_FORMAT "$<$<CONFIG:Debug,RelWithDebInfo,Development>:ProgramDatabase>")
endif()

# The tools: Dear ImGui and ImGuizmo, which a tool draws its panels with
# (AlphaEngine::imgui), the overlay renderers of the GPU backends, the CPU
# profiler's zones (by default; see ALPHAENGINE_PROFILER below), shader,
# script and texture hot reload, the validation layer, the debug-draw pass
# and the ground grid. ALPHAENGINE_TOOLS_ENABLED is the one
# condition every tools gate of the build uses, a generator expression so
# a multi-config generator agrees with a single-config one: true in Debug
# and Development, or false in every configuration when the tools are off
# (ALPHAENGINE_WITH_TOOLS). The ALPHAENGINE_TOOLS definition it adds to
# alpha_core, public so every module and the code built on them sees it, is
# the gate the C++ code tests (#if defined(ALPHAENGINE_TOOLS)).
if(ALPHAENGINE_WITH_TOOLS)
    set(ALPHAENGINE_TOOLS_ENABLED "$<CONFIG:Debug,Development>")
else()
    set(ALPHAENGINE_TOOLS_ENABLED "0")
endif()

# Add debug definitions and flags. Use generator expressions so this works
# correctly with multi-config generators (e.g. Visual Studio) where
# CMAKE_BUILD_TYPE is empty at configure time. With CMP0141 NEW, MSVC
# Debug gets its debug information from CMAKE_MSVC_DEBUG_INFORMATION_FORMAT
# above, so only /Od is added here. _DEBUG marks the unoptimised Debug
# configuration alone (MSVC's debug runtime defines it as well); the
# engine's tools gate is ALPHAENGINE_TOOLS, not _DEBUG.
add_compile_definitions($<$<CONFIG:Debug>:_DEBUG>)
if (CMAKE_CXX_COMPILER_ID STREQUAL "MSVC")
    add_compile_options($<$<CONFIG:Debug>:/Od>)
else()
    add_compile_options($<$<CONFIG:Debug>:-g> $<$<CONFIG:Debug>:-O0>)
endif()

# Sanitizers. ALPHAENGINE_SANITIZE is the value handed to -fsanitize=
# ("address,undefined" or "thread"; ASan and TSan cannot be combined). It is
# applied directory-wide from this point on, so every target configured
# below — the engine and the fetched dependencies (SDL3, ...) — is
# instrumented with the same runtime, which is what keeps a report inside
# SDL's code readable and avoids mixing instrumented and uninstrumented
# objects in one link. GCC / Clang only: MSVC spells its (ASan-only) support
# differently and the CI smoke job's sanitizer entry runs on Linux.
set(ALPHAENGINE_SANITIZE "" CACHE STRING
    "Sanitizers to build with, as the -fsanitize= value (e.g. address,undefined or thread); empty for none")
if(ALPHAENGINE_SANITIZE)
    if(CMAKE_CXX_COMPILER_ID STREQUAL "MSVC")
        message(FATAL_ERROR "ALPHAENGINE_SANITIZE is only supported with GCC or Clang")
    endif()
    add_compile_options(-fsanitize=${ALPHAENGINE_SANITIZE} -fno-omit-frame-pointer)
    add_link_options(-fsanitize=${ALPHAENGINE_SANITIZE})
endif()

list(APPEND CMAKE_MODULE_PATH "${PROJECT_SOURCE_DIR}/cmake")
# The web build (Emscripten): what it needs before any target is defined,
# and its host tools (see cmake/web.cmake).
if(EMSCRIPTEN)
    include(web)
endif()

include(engine_version)
add_definitions(-DVERSION_MAJOR=${PROJECT_VERSION_MAJOR})
add_definitions(-DVERSION_MINOR=${PROJECT_VERSION_MINOR})
add_definitions(-DVERSION_PATCH=${PROJECT_VERSION_PATCH})

if(APPLE)
    execute_process(COMMAND 
        xcrun --show-sdk-path OUTPUT_VARIABLE MACOS_SDK_PATH 
        OUTPUT_STRIP_TRAILING_WHITESPACE)
    set(CMAKE_OSX_SYSROOT ${MACOS_SDK_PATH})
endif(APPLE)

# The top-level build writes its executables and libraries to the source
# tree's Binaries/; as a subproject the engine leaves them in its build
# directory, and the game's own targets go where the game puts them.
# ALPHAENGINE_BINARIES_DIR names another directory, as the web build's
# native build of its host tools does (cmake/web.cmake).
if(PROJECT_IS_TOP_LEVEL)
    set(ALPHAENGINE_BINARIES_DIR "${PROJECT_SOURCE_DIR}/Binaries" CACHE PATH
        "Where the top-level build writes its executables and libraries")
    set(LIBRARY_OUTPUT_PATH ${ALPHAENGINE_BINARIES_DIR}/)
    set(EXECUTABLE_OUTPUT_PATH ${ALPHAENGINE_BINARIES_DIR}/)
    add_custom_target(build-time-make-directory ALL
        COMMAND ${CMAKE_COMMAND} -E make_directory "${ALPHAENGINE_BINARIES_DIR}")
endif()
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_VERBOSE_MAKEFILE false)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

set(VENDOR_ROOT ${PROJECT_SOURCE_DIR}/vendor/)

# The engine modules, lowest layer first. Each is a static library whose
# sources the per-directory CMakeLists.txt files contribute through
# target_sources(), with explicit file lists.
#
#   alpha_core      math, containers, logging, events, jobs, time, hashing,
#                   settings, OS services, the VFS and audio mixing
#   alpha_platform  the SDL3 layer: window, event pump, input translation,
#                   audio device, paths and dynamic libraries
#   alpha_rhi       the gpu:: device interface, the Vulkan backend (and the
#                   Metal one on Apple platforms), the shader compiler and
#                   the shader library
#   alpha_assets    CPU import: images, fonts, KTX2, glTF, tangents and
#                   vertex formats
#   alpha_render    the renderer and its world, passes, materials,
#                   renderables, GPU resources, lighting, cameras and debug
#                   drawing
#   alpha_world     scenes, nodes, components, physics, animation,
#                   scripting, serialisation, reflection and the engine
#   alpha_app       the application: the project it runs, the engine, the
#                   frame loop and the start-up and shutdown around them
#
# The runner, alpha_runner (app/runner/), is an object library holding the
# main() alpha_add_game() links into a game's executable; the game's entry
# point (app::register_modules) offers each of its modules to the
# application by name, and the project it runs names the modules to
# install. The engine defines no game of its own and has no editor: a
# tool, such as the editor AlphaEditor (github.com/TommyRadan/AlphaEditor),
# is a project of its own built on the tools contract (AlphaEngine::tools;
# see cmake/AlphaEngineGame.cmake) that plugs into the engine's extension
# points for tools (runtime/tool.hpp).
#
# alpha_tests is the unit-test executable (tests/), built on doctest
# against the engine libraries with no window, GPU device or audio
# device. It is left out of the default build: `cmake --build build
# --target alpha_tests` builds it.
add_library(alpha_core STATIC)
add_library(alpha_platform STATIC)
add_library(alpha_rhi STATIC)
add_library(alpha_assets STATIC)
add_library(alpha_render STATIC)
add_library(alpha_world STATIC)
add_library(alpha_app STATIC)
add_library(alpha_runner OBJECT)
if(ALPHAENGINE_SHARED)
    add_library(alpha_engine_shared SHARED)
endif()
# The runner by the name alpha_add_game() links it under, which an
# installed package's imported target carries as well (see
# cmake/install_package.cmake).
add_library(AlphaEngine::runner ALIAS alpha_runner)
if(ALPHAENGINE_BUILD_TESTS)
    add_executable(alpha_tests EXCLUDE_FROM_ALL)
endif()
# alpha_cook is the cook step's tool (assets/cook_main.cpp): it turns a
# project's source content into the cooked content a shipped build loads,
# on the CPU asset module alone, so it starts no window or GPU device.
# The engine depends on it, so every build of the engine has its cook.
# The web build takes the tools from the build machine instead
# (cmake/web.cmake).
if(NOT EMSCRIPTEN)
    add_executable(alpha_cook)
    target_sources(alpha_cook PRIVATE assets/cook_main.cpp assets/build_coordinator.cpp assets/build_coordinator.hpp
        assets/build_http.cpp assets/build_http.hpp assets/ddc_http.cpp assets/ddc_http.hpp)
    # alpha_ddc_server is a minimal derived data cache server (assets/
    # ddc_server_main.cpp) for a team without a shared folder: the cook's
    # derived data over HTTP. Its HTTP layer (assets/ddc_http.hpp,
    # assets/build_http.hpp) is built into the build tools alone, never into
    # the engine.
    add_executable(alpha_ddc_server)
    target_sources(alpha_ddc_server PRIVATE assets/ddc_server_main.cpp assets/build_http.cpp assets/build_http.hpp
        assets/ddc_http.cpp assets/ddc_http.hpp)
    # alpha_build_coordinator hands the units of the build tools' jobs to
    # the workers that register with it (assets/build_coordinator.hpp), built
    # into the build tools alone as well.
    add_executable(alpha_build_coordinator)
    target_sources(alpha_build_coordinator PRIVATE assets/build_coordinator_main.cpp assets/build_coordinator.cpp
        assets/build_coordinator.hpp assets/build_http.cpp assets/build_http.hpp)
    # alpha_shaderc is the build's shader compiler (rendering_engine/gpu/
    # shaderc_main.cpp): it compiles the shader variants the engine's
    # shaders/variants.json and a game's variants.json list into the table a
    # game built without runtime shader compilation links (see
    # shaders/CMakeLists.txt and alpha_add_game()). It links the CPU asset
    # module beside the RHI to generate the shaders of a game's material
    # graphs (assets/material_graph.hpp) as the engine serves them.
    add_executable(alpha_shaderc)
    target_sources(alpha_shaderc PRIVATE rendering_engine/gpu/shaderc_main.cpp assets/build_coordinator.cpp
        assets/build_coordinator.hpp assets/build_http.cpp assets/build_http.hpp assets/ddc_http.cpp
        assets/ddc_http.hpp)
endif()

# The module dependencies. A module's public headers use the types of the
# modules it links PUBLIC, so those reach its dependents as well: the
# world sees the gpu:: interface through the renderer. The third-party
# libraries are linked where each is fetched, below.
#
# The build holds every module's #include lines to these links (see
# cmake/module_includes.cmake): a module may include the headers of the
# modules it links and of those they link PUBLIC, and a header of any
# other module fails the build. A module owns the headers under its
# directories.
include(module_includes)
alpha_module_directories(alpha_core core)
alpha_module_directories(alpha_platform platform)
alpha_module_directories(alpha_rhi rendering_engine/gpu)
alpha_module_directories(alpha_assets assets)
alpha_module_directories(alpha_render rendering_engine)
alpha_module_directories(alpha_world runtime)
alpha_module_directories(alpha_app app)
alpha_include_root(app/include)
alpha_module_directories(alpha_runner app/runner)
# The runner includes the engine through its public API alone, as game code
# does.
alpha_module_include_only(alpha_runner app/include/alpha)
if(ALPHAENGINE_BUILD_TESTS)
    alpha_module_directories(alpha_tests tests)
endif()
target_link_libraries(alpha_platform PUBLIC alpha_core)
target_link_libraries(alpha_rhi PUBLIC alpha_core)
target_link_libraries(alpha_assets PUBLIC alpha_core)
target_link_libraries(alpha_render PUBLIC alpha_core alpha_rhi alpha_assets)
target_link_libraries(alpha_world PUBLIC alpha_core alpha_platform alpha_assets alpha_render)
target_link_libraries(alpha_app PUBLIC alpha_world)
target_link_libraries(alpha_runner PUBLIC alpha_api)
if(ALPHAENGINE_BUILD_TESTS)
    target_link_libraries(alpha_tests PRIVATE alpha_world alpha_app)
endif()
if(NOT EMSCRIPTEN)
    target_link_libraries(alpha_cook PRIVATE alpha_assets)
    target_link_libraries(alpha_ddc_server PRIVATE alpha_assets)
    target_link_libraries(alpha_build_coordinator PRIVATE alpha_assets)
    target_link_libraries(alpha_shaderc PRIVATE alpha_rhi alpha_assets)
    # The table holds each variant in the code the build's backends read
    # (cmake/features.cmake): SPIR-V for Vulkan and for Metal, which
    # translates it, DXIL for Direct3D 12 and WGSL for WebGPU.
    if(ALPHAENGINE_WITH_VULKAN OR ALPHAENGINE_WITH_METAL)
        target_compile_definitions(alpha_shaderc PRIVATE ALPHAENGINE_SHADERC_SPIRV)
    endif()
    if(ALPHAENGINE_WITH_D3D12)
        target_compile_definitions(alpha_shaderc PRIVATE ALPHAENGINE_SHADERC_DXIL)
    endif()
    if(ALPHAENGINE_WITH_WEBGPU)
        target_compile_definitions(alpha_shaderc PRIVATE ALPHAENGINE_SHADERC_WGSL)
    endif()
endif()

# alpha_add_game() and the engine's compiler settings for a first-party
# target, alpha_target_settings(), with ALPHAENGINE_WARNINGS_AS_ERRORS
# (see cmake/AlphaEngineGame.cmake); every game and tool built on the
# engine uses them, and the engine's own targets below take the settings.
include(AlphaEngineGame)
# Plugins, the engine extensions outside its repository a game names in
# alpha_add_game(... PLUGINS) (see cmake/plugins.cmake).
include(plugins)
# The scripts a game's checks run, part of the contract as alpha_add_game()
# is: record_shader_variants.py, which keeps a game's manifest of shader
# variants in step with its runs, compare_capture.py, which compares two
# captures of a game, compare_cook.py, which lists the files two cooks
# of a game's content differ in, and serve_web.py and run_web_game.mjs,
# which serve a web game's package and run it in headless Chromium. An
# installed package carries them too
# (cmake/install_package.cmake), and a game's build finds them in this
# directory either way.
set(ALPHAENGINE_SCRIPTS_DIR "${PROJECT_SOURCE_DIR}/scripts" CACHE INTERNAL
    "The engine's scripts a game runs (record_shader_variants.py, compare_capture.py, compare_cook.py, serve_web.py)")

# Writes to <out_var> the compile options that put each of the given
# directories on the include path as a system directory (-isystem,
# /external:I), for a source file that receives a library's headers
# through its own properties: a source property's INCLUDE_DIRECTORIES
# has no system form.
function(alpha_system_include_options out_var)
    string(STRIP "${CMAKE_INCLUDE_SYSTEM_FLAG_CXX}" flag)
    if(NOT flag)
        set(flag -I)
    endif()
    set(options "")
    foreach(directory IN LISTS ARGN)
        list(APPEND options ${flag} ${directory})
    endforeach()
    set(${out_var} "${options}" PARENT_SCOPE)
endfunction()

# The first-party targets this build defines, besides shader_registry and
# the games alpha_add_game() defines.
set(ALPHAENGINE_TARGETS
    alpha_core alpha_platform alpha_rhi alpha_assets alpha_render alpha_world alpha_app
    alpha_runner)
if(NOT EMSCRIPTEN)
    list(APPEND ALPHAENGINE_TARGETS alpha_cook alpha_shaderc alpha_ddc_server alpha_build_coordinator)
endif()
if(ALPHAENGINE_SHARED)
    list(APPEND ALPHAENGINE_TARGETS alpha_engine_shared)
endif()
# The targets among them built on the public API alone, as game code is:
# the runner, whose main() a game's executable links.
set(ALPHAENGINE_GAME_TARGETS alpha_runner)
if(ALPHAENGINE_BUILD_TESTS)
    list(APPEND ALPHAENGINE_TARGETS alpha_tests)
endif()
foreach(target IN LISTS ALPHAENGINE_TARGETS)
    alpha_target_settings(${target})
endforeach()

# First-party code includes an engine header by its path from the source
# root (<runtime/scene.hpp>). The source root is a PRIVATE include
# directory of each engine target, so it reaches no target that links
# one: game code, the games alpha_add_game() defines and the runners
# whose main() they link, sees the public API's include directory alone
# (see alpha_api in app/CMakeLists.txt). A tool sees the source root
# through the tools API (AlphaEngine::tools).
foreach(target IN LISTS ALPHAENGINE_TARGETS)
    if(NOT target IN_LIST ALPHAENGINE_GAME_TARGETS)
        target_include_directories(${target} PRIVATE ${PROJECT_SOURCE_DIR})
    endif()
endforeach()

# The manifest alpha_windows_manifest() and alpha_add_game() embed in an
# MSVC executable (see cmake/AlphaEngineGame.cmake).
set_property(GLOBAL PROPERTY ALPHAENGINE_WINDOWS_MANIFEST "${PROJECT_SOURCE_DIR}/platform/windows/alpha_engine.manifest")
# The include directory a game's table of precompiled shader variants
# (alpha_add_game()) finds the engine header it includes in,
# <rendering_engine/gpu/precompiled_shaders.hpp>.
set_property(GLOBAL PROPERTY ALPHAENGINE_SHADER_TABLE_INCLUDE_DIR "${PROJECT_SOURCE_DIR}")

if(ALPHAENGINE_BUILD_TESTS)
    alpha_windows_manifest(alpha_tests)
endif()

target_compile_definitions(alpha_core PUBLIC $<${ALPHAENGINE_TOOLS_ENABLED}:ALPHAENGINE_TOOLS>)

# <alpha/config.hpp>, the features this build has (cmake/features.cmake),
# in an include directory of alpha_core's own, public so every module and
# game code read the same values.
set(ALPHAENGINE_CONFIG_INCLUDE_DIR ${PROJECT_BINARY_DIR}/config_generated)
alpha_write_feature_config(${ALPHAENGINE_CONFIG_INCLUDE_DIR})
target_include_directories(alpha_core PUBLIC $<BUILD_INTERFACE:${ALPHAENGINE_CONFIG_INCLUDE_DIR}>)

# The CPU profiler's zone macros (core/profiler.hpp). "auto" defines
# ALPHAENGINE_PROFILING in the tools configurations (Debug and
# Development, ALPHAENGINE_TOOLS_ENABLED), "on" for every
# configuration and "off" for none; without the definition PROFILE_SCOPE,
# PROFILE_FRAME and PROFILE_THREAD compile to nothing. The definition is
# public on alpha_core, so every module that includes the header sees the
# same value.
set(ALPHAENGINE_PROFILER "auto" CACHE STRING
    "CPU profiler zones: auto (Debug and Development), on (every configuration) or off")
set_property(CACHE ALPHAENGINE_PROFILER PROPERTY STRINGS auto on off)
string(TOLOWER "${ALPHAENGINE_PROFILER}" ALPHAENGINE_PROFILER_MODE)
if(ALPHAENGINE_PROFILER_MODE STREQUAL "auto")
    target_compile_definitions(alpha_core PUBLIC $<${ALPHAENGINE_TOOLS_ENABLED}:ALPHAENGINE_PROFILING>)
elseif(ALPHAENGINE_PROFILER_MODE STREQUAL "on")
    target_compile_definitions(alpha_core PUBLIC ALPHAENGINE_PROFILING)
elseif(NOT ALPHAENGINE_PROFILER_MODE STREQUAL "off")
    message(FATAL_ERROR "ALPHAENGINE_PROFILER must be auto, on or off (got '${ALPHAENGINE_PROFILER}')")
endif()

add_subdirectory(core)
add_subdirectory(platform)
add_subdirectory(assets)
add_subdirectory(rendering_engine)
add_subdirectory(runtime)
add_subdirectory(app)
if(ALPHAENGINE_BUILD_TESTS)
    add_subdirectory(tests)
endif()

# Shaders — the HLSL sources under shaders/ are embedded into the
# shader_registry library at build time (see shaders/CMakeLists.txt) and
# looked up through rendering_engine/gpu/shader_library. Tools builds
# (Debug and Development) also know where the source tree's shaders/
# directory is so a shader can be edited on disk and picked up without a
# C++ rebuild (ALPHAENGINE_SHADER_DIR overrides the location).
add_subdirectory(shaders)
target_link_libraries(alpha_rhi PRIVATE shader_registry)
# The precompiled shader variants: each game compiles a table of its own
# (alpha_add_game()), which registers itself with the engine as the game
# starts, so the static modules and the shared engine alike serve it; a
# target that registers none, the unit tests and the shader compiler
# itself among them, compiles every shader at run time.
target_compile_definitions(alpha_rhi PRIVATE
    $<${ALPHAENGINE_TOOLS_ENABLED}:ALPHAENGINE_SHADER_SOURCE_DIR="${PROJECT_SOURCE_DIR}/shaders">)

# What code built on the engine compiles and links with, as the engine's
# own targets do: C++20, libc++ under Clang (see alpha_target_settings)
# and the sanitizers of ALPHAENGINE_SANITIZE, which the engine applies to
# its own directory alone, so code built outside it (a game's, a tool's)
# is instrumented with the same runtime. AlphaEngine::Engine and the tools
# API carry it.
add_library(alpha_build_settings INTERFACE)
target_compile_features(alpha_build_settings INTERFACE cxx_std_20)
if(NOT EMSCRIPTEN)
    target_compile_options(alpha_build_settings INTERFACE $<$<CXX_COMPILER_ID:Clang,AppleClang>:-stdlib=libc++>)
    target_link_options(alpha_build_settings INTERFACE $<$<CXX_COMPILER_ID:Clang,AppleClang>:-stdlib=libc++>)
endif()
if(ALPHAENGINE_SANITIZE)
    target_compile_options(alpha_build_settings INTERFACE
        -fsanitize=${ALPHAENGINE_SANITIZE} -fno-omit-frame-pointer)
    target_link_options(alpha_build_settings INTERFACE -fsanitize=${ALPHAENGINE_SANITIZE})
endif()

# AlphaEngine::Engine, the target a game links: the application and the
# public API (alpha_api: the <alpha/...> headers and the engine headers
# they reach, and nothing else of the engine; the static modules, or the
# shared engine with ALPHAENGINE_SHARED) and the build settings above.
add_library(alpha_engine INTERFACE)
add_library(AlphaEngine::Engine ALIAS alpha_engine)
target_link_libraries(alpha_engine INTERFACE alpha_api alpha_build_settings)

# AlphaEngine::imgui, Dear ImGui and ImGuizmo as a tool draws with them:
# in the tools configurations (Debug and Development) the imgui library
# below and the ALPHAENGINE_HAS_IMGUI definition, and nothing in the
# others, which never compile or link ImGui. The tool links its own copy:
# with the shared engine (ALPHAENGINE_SHARED) the library holds another,
# behind the GPU backends' overlay renderers, which the tool hands its
# context and allocator (runtime::tool_context::create_overlay_renderer,
# gpu::overlay_context); ImGui's SDL3 platform backend and the engine
# share the one shared SDL.
add_library(alpha_imgui INTERFACE)
add_library(AlphaEngine::imgui ALIAS alpha_imgui)
target_link_libraries(alpha_imgui INTERFACE $<${ALPHAENGINE_TOOLS_ENABLED}:imgui>)
target_compile_definitions(alpha_imgui INTERFACE $<${ALPHAENGINE_TOOLS_ENABLED}:ALPHAENGINE_HAS_IMGUI>)

# AlphaEngine::tools, the tools API (alpha_tools_api, app/CMakeLists.txt)
# under its contract name: the static modules, or the shared engine with
# ALPHAENGINE_SHARED.
add_library(AlphaEngine::tools ALIAS alpha_tools_api)

# The tools gate, which a game or a tool reads from either contract target
# (get_target_property(<var> AlphaEngine::Engine ALPHAENGINE_TOOLS_ENABLED)):
# a generator expression, true in the configurations with the tools (Debug
# and Development).
set_target_properties(alpha_engine alpha_tools_api PROPERTIES
    ALPHAENGINE_TOOLS_ENABLED "${ALPHAENGINE_TOOLS_ENABLED}")
# The engine's built-in content (assets/engine_content.hpp): a game reads
# the directory from this property to install it beside its executable as
# engine_content/, and passes it to alpha_cook's --engine-content.
set_target_properties(alpha_engine PROPERTIES
    ALPHAENGINE_ENGINE_CONTENT_DIR "${PROJECT_SOURCE_DIR}/engine_content")
add_executable(AlphaEngine::cook ALIAS alpha_cook)
add_executable(AlphaEngine::shaderc ALIAS alpha_shaderc)
# The web build has no derived data cache server or build coordinator of its own.
if(NOT EMSCRIPTEN)
    add_executable(AlphaEngine::ddc_server ALIAS alpha_ddc_server)
    add_executable(AlphaEngine::build_coordinator ALIAS alpha_build_coordinator)
endif()

# Threads — the core worker pool (core/job_pool) uses std::thread. MSVC links its
# threading support implicitly; on Linux this pulls in pthread.
# The web build's exceptions and, with ALPHAENGINE_WEB_THREADS, its threads
# (cmake/web.cmake) reach the game's targets through alpha_core: one compiled
# without them does not link with the engine. Without web threads there is no
# -pthread, which would make a page that runs only cross-origin isolated.
if(EMSCRIPTEN)
    target_compile_options(alpha_core PUBLIC ${alpha_web_compile_options})
    target_link_options(alpha_core PUBLIC ${alpha_web_link_options})
else()
    set(THREADS_PREFER_PTHREAD_FLAG ON)
    find_package(Threads REQUIRED)
    target_link_libraries(alpha_core PUBLIC Threads::Threads)
endif()

# The third-party libraries. Each is fetched from source with
# FetchContent and pinned, under the FetchContent name its declaration
# below gives (SDL3, glm, json, vma, d3d12ma, imgui, imguizmo,
# JoltPhysics, ktx, meshoptimizer, xatlas, harfbuzz, yoga, lua, sol2, doctest; dxc in
# cmake/dxc.cmake, metal_cpp and spirv_cross in cmake/metal.cmake, ogg,
# vorbis and opus in cmake/audio_codecs.cmake), and
# declared SYSTEM, so its headers are system headers to the engine and to
# a game. A game that adds the engine supplies its own copy of one through
# FetchContent itself, which keeps the first declaration of a name:
#
#   - declaring the same name before add_subdirectory() of the engine
#     makes the game's declaration the one used: another version, a fork
#     or a local SOURCE_DIR, or FIND_PACKAGE_ARGS to take an installed
#     package, which must then provide the targets the engine links
#     (SDL3::SDL3-static, or SDL3::SDL3-shared with ALPHAENGINE_SHARED,
#     glm::glm-header-only,
#     nlohmann_json::nlohmann_json, GPUOpen::VulkanMemoryAllocator,
#     doctest::doctest, Ogg::ogg, Vorbis::vorbis, Vorbis::vorbisenc,
#     Opus::opus; Jolt, ktx_read, meshoptimizer, xatlas, harfbuzz and yogacore as the
#     libraries' own builds name them);
#   - FETCHCONTENT_SOURCE_DIR_<NAME> (the name upper-cased) points the
#     engine's own declaration at a local checkout, for an offline build.
#
# The shared engine (ALPHAENGINE_SHARED) compiles them with hidden
# visibility, so it exports none of their symbols; CMP0063 applies the
# preset to their static libraries whatever CMake version they declare.
if(ALPHAENGINE_SHARED)
    set(CMAKE_POLICY_DEFAULT_CMP0063 NEW)
    set(CMAKE_C_VISIBILITY_PRESET hidden)
    set(CMAKE_CXX_VISIBILITY_PRESET hidden)
    set(CMAKE_OBJCXX_VISIBILITY_PRESET hidden)
    set(CMAKE_VISIBILITY_INLINES_HIDDEN ON)
endif()
include(FetchContent)

# SDL3 — fetched and built from source: statically into the engine, or,
# with the shared engine (ALPHAENGINE_SHARED), as a shared library of its
# own (SDL3.dll, libSDL3.so, libSDL3.dylib) beside the engine's. A tool
# built on the shared engine calls SDL as well (Dear ImGui's SDL3
# platform backend, AlphaEngine::imgui) on the window and the events the
# engine's SDL owns, so both link the one shared SDL; a copy of SDL inside
# the engine's library would be a second SDL to the tool's.
# ALPHAENGINE_SDL_TARGET names the target the engine links.
if(ALPHAENGINE_SHARED)
    set(SDL_STATIC OFF CACHE BOOL "" FORCE)
    set(SDL_SHARED ON CACHE BOOL "" FORCE)
    set(ALPHAENGINE_SDL_TARGET SDL3::SDL3-shared)
else()
    set(SDL_STATIC ON CACHE BOOL "" FORCE)
    set(SDL_SHARED OFF CACHE BOOL "" FORCE)
    set(ALPHAENGINE_SDL_TARGET SDL3::SDL3-static)
endif()
set(SDL_TEST_LIBRARY OFF CACHE BOOL "" FORCE)
set(SDL_TESTS OFF CACHE BOOL "" FORCE)
set(SDL_EXAMPLES OFF CACHE BOOL "" FORCE)
set(SDL_INSTALL OFF CACHE BOOL "" FORCE)
set(SDL_DISABLE_INSTALL ON CACHE BOOL "" FORCE)
# SDL's audio subsystem, and with it the platform audio drivers SDL
# would build, only for the engine's audio.
set(SDL_AUDIO ${ALPHAENGINE_WITH_AUDIO} CACHE BOOL "" FORCE)
FetchContent_Declare(
    SDL3
    GIT_REPOSITORY https://github.com/libsdl-org/SDL.git
    GIT_TAG release-3.2.0
    GIT_SHALLOW TRUE
    SYSTEM
)
FetchContent_MakeAvailable(SDL3)
target_link_libraries(alpha_platform PRIVATE ${ALPHAENGINE_SDL_TARGET})
# The crash handler (platform/crash_handler) symbolises stack traces and
# writes minidumps through DbgHelp, a Windows system library.
if(WIN32)
    target_link_libraries(alpha_platform PRIVATE dbghelp)
endif()
# The TCP sockets of core/os/tcp_socket.cpp, which the script debugger listens on, are Winsock on Windows.
if(WIN32)
    target_link_libraries(alpha_core PRIVATE ws2_32)
endif()
# The unit tests call platform's pure SDL translations, whose headers name SDL types.
if(ALPHAENGINE_BUILD_TESTS)
    target_link_libraries(alpha_tests PRIVATE ${ALPHAENGINE_SDL_TARGET})
endif()

# GLM — header-only, fetched from upstream and pinned to 1.0.1. Only
# core/math includes it, through core/math/detail/glm.hpp, which the math
# headers include for their inline bodies; its headers are therefore a
# public usage requirement of alpha_core (as system headers, see
# alpha_system_includes below), while code outside core/math names no
# glm:: type or function.
FetchContent_Declare(
    glm
    GIT_REPOSITORY https://github.com/g-truc/glm.git
    GIT_TAG 1.0.1
    GIT_SHALLOW TRUE
    SYSTEM
)
FetchContent_MakeAvailable(glm)
target_link_libraries(alpha_core PUBLIC glm::glm-header-only)

# nlohmann/json — header-only, fetched from upstream and pinned to v3.11.3.
# Backs the settings.json loader in core/settings_parse, and core's
# settings registry exposes it in its interface. The FetchContent
# name is `json` so an offline build can point FETCHCONTENT_SOURCE_DIR_JSON
# at a local checkout.
set(JSON_BuildTests OFF CACHE INTERNAL "")
FetchContent_Declare(
    json
    GIT_REPOSITORY https://github.com/nlohmann/json.git
    GIT_TAG v3.11.3
    GIT_SHALLOW TRUE
    SYSTEM
)
FetchContent_MakeAvailable(json)
target_link_libraries(alpha_core PUBLIC nlohmann_json::nlohmann_json)

# stb and cgltf — vendored single-header libraries behind the CPU asset
# module's image, font and glTF decoders — and PNanoVDB (v12.0.0,
# Apache-2.0, vendor/pnanovdb/LICENSE.txt), unmodified, the portable reader
# of NanoVDB grids the volume reader and the shaders share.
target_include_directories(alpha_assets SYSTEM PRIVATE ${VENDOR_ROOT}stb/ ${VENDOR_ROOT}cgltf/ ${VENDOR_ROOT}pnanovdb/)

# Vulkan — the GPU backend at rendering_engine/gpu/backend/vulkan/
# links against the loader from the system Vulkan SDK.
#
# The Vulkan SDK is a build dependency whichever backends are on: the
# shader compiler (DXC) and the Metal backend's SPIRV-Cross come from it
# where it has them.
# The web build compiles no shader: its host alpha_shaderc does
# (cmake/web.cmake).
if(NOT EMSCRIPTEN)
    find_package(Vulkan REQUIRED)
    if(ALPHAENGINE_WITH_VULKAN)
        target_link_libraries(alpha_rhi PRIVATE Vulkan::Vulkan)
    endif()

    # DXC — HLSL to SPIR-V for the shader compiler, from the Vulkan SDK or a
    # pinned release (see cmake/dxc.cmake).
    include(dxc)
endif()

# alpha_add_game() (included above) reads the configurations with the
# tools from this global property, since it runs in the game's scope.
set_property(GLOBAL PROPERTY ALPHAENGINE_TOOLS_ENABLED "${ALPHAENGINE_TOOLS_ENABLED}")
# alpha_package_game(), the install rules and the zip package of a game
# (see cmake/packaging.cmake).
include(packaging)

# Metal — the GPU backend at rendering_engine/gpu/backend/metal/, on Apple
# platforms (see cmake/metal.cmake).
if(ALPHAENGINE_WITH_METAL)
    include(metal)
endif()

# WebGPU — the GPU backend at rendering_engine/gpu/backend/webgpu/, on
# native Dawn (see cmake/webgpu.cmake).
if(ALPHAENGINE_WITH_WEBGPU)
    include(webgpu)
endif()

# Vulkan Memory Allocator — header-only, fetched from upstream and
# pinned by release tag like the other dependencies. Its CMakeLists
# exports the GPUOpen::VulkanMemoryAllocator interface target (an
# include directory; install is off for a non-top-level project). The
# Vulkan backend sub-allocates every buffer and image from VMA's memory
# blocks instead of one vkAllocateMemory per resource; the single
# implementation TU is rendering_engine/gpu/backend/vulkan/
# vk_allocator.cpp, and the header lives outside the format / tidy
# scope with the rest of the fetched code.
if(ALPHAENGINE_WITH_VULKAN)
    FetchContent_Declare(
        vma
        GIT_REPOSITORY https://github.com/GPUOpen-LibrariesAndSDKs/VulkanMemoryAllocator.git
        GIT_TAG v3.4.0
        GIT_SHALLOW TRUE
        SYSTEM
    )
    FetchContent_MakeAvailable(vma)
    target_link_libraries(alpha_rhi PRIVATE GPUOpen::VulkanMemoryAllocator)
    # Clang enables -Wnullability-completeness by default and VMA annotates
    # only its public API, so the implementation TU would emit some nine
    # hundred warnings per build; that one warning is silenced for that
    # one file (a vendored-code exemption, set here because source
    # properties apply to targets defined in the same directory).
    if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
        set_source_files_properties(
            ${PROJECT_SOURCE_DIR}/rendering_engine/gpu/backend/vulkan/vk_allocator.cpp
            PROPERTIES COMPILE_OPTIONS "-Wno-nullability-completeness")
    endif()
endif()

# D3D12 Memory Allocator — the Direct3D 12 backend's counterpart of VMA,
# fetched on Windows only and pinned by release tag. Its source is
# fetched without its own CMake project (SOURCE_SUBDIR names a directory
# with no CMakeLists.txt) and its one implementation file built here as a
# small static library, outside the first-party warning settings. The
# backend creates every buffer and texture through it.
if(ALPHAENGINE_WITH_D3D12)
    FetchContent_Declare(
        d3d12ma
        GIT_REPOSITORY https://github.com/GPUOpen-LibrariesAndSDKs/D3D12MemoryAllocator.git
        GIT_TAG v3.0.1
        GIT_SHALLOW TRUE
        SOURCE_SUBDIR no-cmake
        SYSTEM
    )
    FetchContent_MakeAvailable(d3d12ma)
    add_library(d3d12ma STATIC ${d3d12ma_SOURCE_DIR}/src/D3D12MemAlloc.cpp)
    target_include_directories(d3d12ma SYSTEM PUBLIC $<BUILD_INTERFACE:${d3d12ma_SOURCE_DIR}/include>)
    target_link_libraries(d3d12ma PUBLIC d3d12 dxgi dxguid)
    target_link_libraries(alpha_rhi PRIVATE d3d12ma)
endif()

# Dear ImGui — fetched from source and built as a small static library
# from the same explicit-file pattern the rest of the tree uses. ImGui
# ships no CMakeLists, so FetchContent only populates the sources and we
# compile the core plus the SDL3 platform backend and the Vulkan
# renderer backend ourselves. The docking branch is pinned by tag so the
# debug tooling can dock and tear off panels.
#
# ImGui is a tool: it is linked, and the ALPHAENGINE_HAS_IMGUI macro
# defined, in the tools configurations only (Debug and Development,
# ALPHAENGINE_TOOLS_ENABLED), so this also holds for multi-config
# generators (Visual Studio) where CMAKE_BUILD_TYPE is empty at configure
# time. alpha_rhi links it privately: its Vulkan backend holds ImGui's
# Vulkan renderer (the GPU half of a tool's overlay, behind
# gpu::overlay_renderer, so a tool never names a graphics API; every GPU
# backend carries its own ImGui renderer). A tool, which owns the ImGui
# context and draws its panels, links it as AlphaEngine::imgui (above).
# Release builds never link ImGui.
# Without the tools (ALPHAENGINE_WITH_TOOLS) no configuration uses ImGui,
# and neither is fetched.
if(ALPHAENGINE_WITH_TOOLS)
    FetchContent_Declare(
        imgui
        GIT_REPOSITORY https://github.com/ocornut/imgui.git
        GIT_TAG v1.92.8-docking
        GIT_SHALLOW TRUE
        SYSTEM
    )
    FetchContent_MakeAvailable(imgui)

    # ImGuizmo — the 3D translate/rotate/scale gizmo ImGui itself does not
    # provide, fetched the same way and folded into the same `imgui` static
    # library below so it shares its tools-only fate: Release never compiles
    # or links it either. Only its ImGuizmo.{h,cpp} are used; the repository
    # also ships GraphEditor / ImCurveEdit / ImGradient / ImSequencer /
    # ImVectorEditor, unrelated widget libraries the engine does not use, so
    # SOURCE_SUBDIR points at the one directory with no CMakeLists.txt
    # of its own — FetchContent_MakeAvailable then only populates the source
    # (like ImGui above) instead of add_subdirectory-ing ImGuizmo's own
    # ImGuizmo::imguizmo target (and its own copy of every one of those
    # extra widgets) into every configuration. Pinned to the commit that
    # updates ImGuizmo's AddPolyline() / AddRect() calls for the ImGui
    # 1.92.8 argument order above; ImGuizmo's own tags predate that ImGui
    # release.
    FetchContent_Declare(
        imguizmo
        GIT_REPOSITORY https://github.com/CedricGuillemet/ImGuizmo.git
        GIT_TAG 18cef5e031d8c6973d80284c67f60549fafd78c1
        SOURCE_SUBDIR src
        SYSTEM
    )
    FetchContent_MakeAvailable(imguizmo)

    add_library(imgui STATIC
        ${imgui_SOURCE_DIR}/imgui.cpp
        ${imgui_SOURCE_DIR}/imgui_draw.cpp
        ${imgui_SOURCE_DIR}/imgui_tables.cpp
        ${imgui_SOURCE_DIR}/imgui_widgets.cpp
        ${imgui_SOURCE_DIR}/imgui_demo.cpp
        ${imgui_SOURCE_DIR}/backends/imgui_impl_sdl3.cpp
        ${imguizmo_SOURCE_DIR}/src/ImGuizmo.cpp)
    target_include_directories(imgui PUBLIC
        $<BUILD_INTERFACE:${imgui_SOURCE_DIR}>
        $<BUILD_INTERFACE:${imgui_SOURCE_DIR}/backends>
        $<BUILD_INTERFACE:${imguizmo_SOURCE_DIR}/src>)
    # The SDL3 backend needs the SDL headers.
    target_link_libraries(imgui PUBLIC ${ALPHAENGINE_SDL_TARGET})
    # ImGui's renderer of each GPU backend the build has: Vulkan's links
    # against the loader (default Vulkan prototypes).
    if(ALPHAENGINE_WITH_VULKAN)
        target_sources(imgui PRIVATE ${imgui_SOURCE_DIR}/backends/imgui_impl_vulkan.cpp)
        target_link_libraries(imgui PUBLIC Vulkan::Vulkan)
    endif()
    # The Direct3D 12 backend draws the overlay through ImGui's Direct3D 12
    # renderer.
    if(ALPHAENGINE_WITH_D3D12)
        target_sources(imgui PRIVATE ${imgui_SOURCE_DIR}/backends/imgui_impl_dx12.cpp)
        target_link_libraries(imgui PUBLIC d3d12 dxgi)
    endif()
    # On Apple platforms ImGui's Metal backend too, in its metal-cpp form
    # (IMGUI_IMPL_METAL_CPP), which the Metal device's overlay renderer calls;
    # it is Objective-C++ under manual reference counting, as ImGui writes it
    # for metal-cpp.
    if(ALPHAENGINE_WITH_METAL)
        target_sources(imgui PRIVATE ${imgui_SOURCE_DIR}/backends/imgui_impl_metal.mm)
        set_source_files_properties(${imgui_SOURCE_DIR}/backends/imgui_impl_metal.mm
            PROPERTIES COMPILE_DEFINITIONS IMGUI_IMPL_METAL_CPP)
        target_include_directories(imgui SYSTEM PRIVATE ${metal_cpp_SOURCE_DIR})
        target_link_libraries(imgui PUBLIC "-framework Metal" "-framework QuartzCore" "-framework Foundation")
    endif()
    # $<TARGET_NAME:...> names the target so an exported link of it names
    # the package's (cmake/install_package.cmake).
    target_link_libraries(alpha_rhi PRIVATE $<${ALPHAENGINE_TOOLS_ENABLED}:$<TARGET_NAME:imgui>>)
    target_compile_definitions(alpha_rhi PRIVATE $<${ALPHAENGINE_TOOLS_ENABLED}:ALPHAENGINE_HAS_IMGUI>)
endif()

# Jolt Physics — fetched and built as a static library behind the engine's
# physics subsystem (runtime/physics). Jolt keeps its CMake project under
# Build/, and as a non-top-level project it configures only the library;
# the unit tests, samples, viewer and install rules are switched off
# explicitly all the same. The FetchContent name is `JoltPhysics`, so an
# offline build points FETCHCONTENT_SOURCE_DIR_JOLTPHYSICS at a checkout.
#
# The options keep Jolt's build from reaching into ours and ours from
# reaching into Jolt's:
# - no -Werror / /WX (ENABLE_ALL_WARNINGS), no link-time optimisation of
#   its own (only the engine's targets are compiled for LTO; see
#   ALPHAENGINE_LTO below), and CMake's own per-config flags instead of
#   Jolt's overrides;
# - the shared (DLL) MSVC runtime like the rest of the build — Jolt
#   defaults to the static one, which fails the link with a runtime
#   mismatch;
# - RTTI on: engine code derives from Jolt's interfaces (contact
#   listener, layer filters), and UBSan's vptr check needs the typeinfo a
#   -fno-rtti library never emits;
# - the GPU compute interfaces (DX12 / Vulkan / Metal / CPU, which need
#   dxc), the debug renderer, the profiler, object streams and floating-
#   point exceptions off — the engine uses none of them and draws its
#   debug geometry itself;
# - on MSVC, the engine's floating-point model (/fp:precise) in place of
#   the /fp:fast Jolt's own build sets: the engine's physics translation
#   unit includes Jolt's inline math, which the linker shares between the
#   two, so both sides are built on one model. With Jolt on /fp:fast and the
#   engine on /fp:precise, MSVC's optimised builds integrate a body's
#   rotation against its angular velocity (the spin test in
#   tests/runtime/physics_world_tests.cpp holds the direction);
# - x86 instruction sets capped at SSE4.2 (x86-64-v2). Jolt defaults to
#   AVX2 + FMA + F16C + LZCNT/TZCNT, which would make the executable
#   require a Haswell-class CPU; inline functions shared between the
#   physics translation units and the rest of the engine are merged at
#   link time, so whatever those units are compiled for can surface in
#   engine code too.
# Jolt is fetched only for the engine's physics (ALPHAENGINE_WITH_PHYSICS).
if(ALPHAENGINE_WITH_PHYSICS)
    set(TARGET_UNIT_TESTS OFF CACHE BOOL "" FORCE)
    set(TARGET_HELLO_WORLD OFF CACHE BOOL "" FORCE)
    set(TARGET_PERFORMANCE_TEST OFF CACHE BOOL "" FORCE)
    set(TARGET_SAMPLES OFF CACHE BOOL "" FORCE)
    set(TARGET_VIEWER OFF CACHE BOOL "" FORCE)
    set(ENABLE_INSTALL OFF CACHE BOOL "" FORCE)
    set(JPH_BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
    # Positions in doubles (JPH::RVec3 is a double vector), so a body far from
    # the world's origin keeps its place; Jolt adds JPH_DOUBLE_PRECISION to
    # its usage requirements, which reach the physics units below.
    set(DOUBLE_PRECISION ON CACHE BOOL "" FORCE)
    set(ENABLE_ALL_WARNINGS OFF CACHE BOOL "" FORCE)
    set(INTERPROCEDURAL_OPTIMIZATION OFF CACHE BOOL "" FORCE)
    set(OVERRIDE_CXX_FLAGS OFF CACHE BOOL "" FORCE)
    set(GENERATE_DEBUG_SYMBOLS OFF CACHE BOOL "" FORCE)
    set(USE_STATIC_MSVC_RUNTIME_LIBRARY OFF CACHE BOOL "" FORCE)
    set(CPP_RTTI_ENABLED ON CACHE BOOL "" FORCE)
    set(JPH_USE_DX12 OFF CACHE BOOL "" FORCE)
    set(JPH_USE_VK OFF CACHE BOOL "" FORCE)
    set(JPH_USE_MTL OFF CACHE BOOL "" FORCE)
    set(JPH_USE_CPU_COMPUTE OFF CACHE BOOL "" FORCE)
    set(DEBUG_RENDERER_IN_DEBUG_AND_RELEASE OFF CACHE BOOL "" FORCE)
    set(PROFILER_IN_DEBUG_AND_RELEASE OFF CACHE BOOL "" FORCE)
    set(ENABLE_OBJECT_STREAM OFF CACHE BOOL "" FORCE)
    set(FLOATING_POINT_EXCEPTIONS_ENABLED OFF CACHE BOOL "" FORCE)
    set(USE_SSE4_1 ON CACHE BOOL "" FORCE)
    set(USE_SSE4_2 ON CACHE BOOL "" FORCE)
    set(USE_AVX OFF CACHE BOOL "" FORCE)
    set(USE_AVX2 OFF CACHE BOOL "" FORCE)
    set(USE_AVX512 OFF CACHE BOOL "" FORCE)
    set(USE_LZCNT OFF CACHE BOOL "" FORCE)
    set(USE_TZCNT OFF CACHE BOOL "" FORCE)
    set(USE_F16C OFF CACHE BOOL "" FORCE)
    set(USE_FMADD OFF CACHE BOOL "" FORCE)
    # WebAssembly's 128-bit SIMD in the web build, where the x86 options
    # above do not apply.
    if(EMSCRIPTEN)
        set(USE_WASM_SIMD ON CACHE BOOL "" FORCE)
    endif()
    FetchContent_Declare(
        JoltPhysics
        GIT_REPOSITORY https://github.com/jrouwe/JoltPhysics.git
        GIT_TAG v5.6.0
        GIT_SHALLOW TRUE
        SOURCE_SUBDIR Build
        SYSTEM
    )
    FetchContent_MakeAvailable(JoltPhysics)
    # Jolt's own build appends /fp:fast for MSVC; the option given last wins,
    # so this puts Jolt on the engine's floating-point model (see above).
    if(MSVC)
        target_compile_options(Jolt PRIVATE /fp:precise)
    endif()
    # Jolt publishes its configuration as usage requirements: JPH_* defines
    # that must be identical in every translation unit that includes a Jolt
    # header (Jolt checks them against the library in RegisterTypes) plus the
    # matching instruction-set flags. Linking the target normally would push
    # all of that onto every source of the world module, so the module links
    # the library alone — through an interface target whose $<LINK_ONLY:...>
    # link carries no usage requirements — and hands them to the physics
    # implementation units, the only ones that include Jolt, as source
    # properties (set here because source properties apply to targets defined
    # in the same directory). Both sides evaluate the same properties per
    # configuration, so the Debug / Release defines always agree with the
    # library's.
    add_library(jolt_link_only INTERFACE)
    target_link_libraries(jolt_link_only INTERFACE $<LINK_ONLY:Jolt>)
    target_link_libraries(alpha_world PRIVATE jolt_link_only)
    # Jolt's include directory, the repository root, is passed as a system
    # directory, so the engine's warning flags skip Jolt's headers.
    alpha_system_include_options(ALPHAENGINE_JOLT_INCLUDE_OPTIONS ${joltphysics_SOURCE_DIR})
    set_source_files_properties(
        ${PROJECT_SOURCE_DIR}/runtime/physics/physics_world.cpp
        ${PROJECT_SOURCE_DIR}/runtime/physics/soft_body_simulation.cpp
        PROPERTIES
            COMPILE_DEFINITIONS "$<TARGET_PROPERTY:Jolt,INTERFACE_COMPILE_DEFINITIONS>"
            COMPILE_OPTIONS "$<TARGET_PROPERTY:Jolt,INTERFACE_COMPILE_OPTIONS>;${ALPHAENGINE_JOLT_INCLUDE_OPTIONS}")
endif()

# Recast & Detour (recastnavigation) — navigation meshes and pathfinding,
# fetched and built as one small static library from an explicit file
# list, as D3D12MA is: Recast builds a navigation mesh's tiles from
# triangles (assets/navmesh_build), Detour holds the mesh and answers path
# queries and DetourCrowd steers agents (runtime/navigation). Its own CMake
# project is not used (SOURCE_SUBDIR names a directory with no
# CMakeLists.txt): it would add install rules of its own to every game's
# install. The FetchContent name is `recastnavigation`, so an offline build
# points FETCHCONTENT_SOURCE_DIR_RECASTNAVIGATION at a checkout. A
# navigation mesh is built from the scene's colliders, so it is fetched only
# for the engine's physics (ALPHAENGINE_WITH_PHYSICS).
if(ALPHAENGINE_WITH_PHYSICS)
    FetchContent_Declare(
        recastnavigation
        GIT_REPOSITORY https://github.com/recastnavigation/recastnavigation.git
        GIT_TAG v1.6.0
        GIT_SHALLOW TRUE
        SOURCE_SUBDIR no-cmake
        SYSTEM
    )
    FetchContent_MakeAvailable(recastnavigation)
    set(alpha_recast_dir ${recastnavigation_SOURCE_DIR})
    add_library(recastnavigation STATIC
        ${alpha_recast_dir}/Recast/Source/Recast.cpp
        ${alpha_recast_dir}/Recast/Source/RecastAlloc.cpp
        ${alpha_recast_dir}/Recast/Source/RecastArea.cpp
        ${alpha_recast_dir}/Recast/Source/RecastAssert.cpp
        ${alpha_recast_dir}/Recast/Source/RecastContour.cpp
        ${alpha_recast_dir}/Recast/Source/RecastFilter.cpp
        ${alpha_recast_dir}/Recast/Source/RecastLayers.cpp
        ${alpha_recast_dir}/Recast/Source/RecastMesh.cpp
        ${alpha_recast_dir}/Recast/Source/RecastMeshDetail.cpp
        ${alpha_recast_dir}/Recast/Source/RecastRasterization.cpp
        ${alpha_recast_dir}/Recast/Source/RecastRegion.cpp
        ${alpha_recast_dir}/Detour/Source/DetourAlloc.cpp
        ${alpha_recast_dir}/Detour/Source/DetourAssert.cpp
        ${alpha_recast_dir}/Detour/Source/DetourCommon.cpp
        ${alpha_recast_dir}/Detour/Source/DetourNavMesh.cpp
        ${alpha_recast_dir}/Detour/Source/DetourNavMeshBuilder.cpp
        ${alpha_recast_dir}/Detour/Source/DetourNavMeshQuery.cpp
        ${alpha_recast_dir}/Detour/Source/DetourNode.cpp
        ${alpha_recast_dir}/DetourCrowd/Source/DetourCrowd.cpp
        ${alpha_recast_dir}/DetourCrowd/Source/DetourLocalBoundary.cpp
        ${alpha_recast_dir}/DetourCrowd/Source/DetourObstacleAvoidance.cpp
        ${alpha_recast_dir}/DetourCrowd/Source/DetourPathCorridor.cpp
        ${alpha_recast_dir}/DetourCrowd/Source/DetourPathQueue.cpp
        ${alpha_recast_dir}/DetourCrowd/Source/DetourProximityGrid.cpp)
    target_include_directories(recastnavigation SYSTEM PUBLIC
        $<BUILD_INTERFACE:${alpha_recast_dir}/Recast/Include>
        $<BUILD_INTERFACE:${alpha_recast_dir}/Detour/Include>
        $<BUILD_INTERFACE:${alpha_recast_dir}/DetourCrowd/Include>)
    # Detour's crowd hashes a grid cell in signed integers that overflow away
    # from the origin and counts on them wrapping, as they do with MSVC.
    target_compile_options(recastnavigation PRIVATE $<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-fwrapv>)
    target_link_libraries(alpha_assets PRIVATE recastnavigation)
    target_link_libraries(alpha_world PRIVATE recastnavigation)
endif()

# KTX-Software — libktx's read-only library (ktx_read), fetched and built
# statically behind the KTX2 decoder of the CPU asset module
# (assets/texture_decode): the KTX2 container, its zstd /
# zlib supercompression, the Basis Universal transcoder (ETC1S / UASTC to
# BC1-7, ASTC 4x4 or RGBA8) and the ASTC decoder it links. The tools, tests,
# docs, bindings, ETC unpacking and the GL / Vulkan upload helpers are
# off (the engine uploads through its own gpu device), and the directory is
# excluded from `all`, so the full libktx with the Basis and ASTC encoders is
# configured but never built. The FetchContent name is `ktx`, so an offline
# build points FETCHCONTENT_SOURCE_DIR_KTX at a checkout; the CTS test
# submodule is not cloned. KTX's configure needs CMake 3.22 and bash (Git
# for Windows' on Windows) and reads its version from the checkout's tag.
# astc-encoder is capped at SSE4.1 for the same reason as Jolt above (KTX
# defaults it to AVX2), and BUILD_SHARED_LIBS is held off only around the
# fetch because KTX defaults to a shared libktx.
set(KTX_FEATURE_TESTS OFF CACHE BOOL "" FORCE)
set(KTX_FEATURE_TOOLS OFF CACHE BOOL "" FORCE)
set(KTX_FEATURE_DOC OFF CACHE BOOL "" FORCE)
set(KTX_FEATURE_JNI OFF CACHE BOOL "" FORCE)
set(KTX_FEATURE_PY OFF CACHE BOOL "" FORCE)
set(KTX_FEATURE_ETC_UNPACK OFF CACHE BOOL "" FORCE)
set(KTX_FEATURE_GL_UPLOAD OFF CACHE BOOL "" FORCE)
set(KTX_FEATURE_VK_UPLOAD OFF CACHE BOOL "" FORCE)
set(BASISU_SUPPORT_OPENCL OFF CACHE BOOL "" FORCE)
set(ASTCENC_ISA_SSE41 ON CACHE BOOL "" FORCE)
set(ALPHAENGINE_BUILD_SHARED_LIBS_SAVED ${BUILD_SHARED_LIBS})
set(BUILD_SHARED_LIBS OFF)
FetchContent_Declare(
    ktx
    GIT_REPOSITORY https://github.com/KhronosGroup/KTX-Software.git
    GIT_TAG v4.4.2
    GIT_SHALLOW TRUE
    GIT_SUBMODULES ""
    SYSTEM
)
FetchContent_MakeAvailable(ktx)
set(BUILD_SHARED_LIBS ${ALPHAENGINE_BUILD_SHARED_LIBS_SAVED})
set_property(DIRECTORY ${ktx_SOURCE_DIR} PROPERTY EXCLUDE_FROM_ALL TRUE)
target_link_libraries(alpha_assets PRIVATE ktx_read)

# meshoptimizer — the cook step's mesh optimisation and level-of-detail
# simplification (assets/mesh_optimize.hpp). Built as a static library
# and linked privately: only the assets module calls it.
FetchContent_Declare(
    meshoptimizer
    GIT_REPOSITORY https://github.com/zeux/meshoptimizer.git
    GIT_TAG v0.24
    GIT_SHALLOW TRUE
    SYSTEM
)
FetchContent_MakeAvailable(meshoptimizer)
set_property(DIRECTORY ${meshoptimizer_SOURCE_DIR} PROPERTY EXCLUDE_FROM_ALL TRUE)
target_link_libraries(alpha_assets PRIVATE meshoptimizer)

# xatlas — the cook step's lightmap UV generation (assets/lightmap_uv.hpp):
# it cuts a mesh into charts and packs them into one square. It has no
# CMake project of its own (SOURCE_SUBDIR names a directory with no
# CMakeLists.txt); its one implementation file is built here as a small
# static library, outside the first-party warning settings, and linked
# privately: only the assets module calls it. It has no release tags, so
# it is pinned by commit.
# It is built without its task scheduler (XA_MULTITHREADED=0), so an
# unwrap runs on the calling thread alone. The scheduler starts a worker
# for every hardware thread but one with each atlas, and its destructor
# wakes each worker without holding the worker's mutex: a wakeup that
# lands between the worker's check and its wait is lost, and the
# destructor's join never returns. The unit tests watch its allocations
# (xatlas::SetAlloc) to see that no other thread runs it.
FetchContent_Declare(
    xatlas
    GIT_REPOSITORY https://github.com/jpcy/xatlas.git
    GIT_TAG f700c7790aaa030e794b52ba7791a05c085faf0c
    SOURCE_SUBDIR no-cmake
    SYSTEM
)
FetchContent_MakeAvailable(xatlas)
add_library(xatlas STATIC ${xatlas_SOURCE_DIR}/source/xatlas/xatlas.cpp)
target_include_directories(xatlas SYSTEM PUBLIC $<BUILD_INTERFACE:${xatlas_SOURCE_DIR}/source/xatlas>)
target_compile_definitions(xatlas PRIVATE XA_MULTITHREADED=0)
# It calls realloc and qsort without including <stdlib.h>, which Emscripten's
# libc++ does not bring in with the headers it does include.
if(EMSCRIPTEN)
    target_compile_options(xatlas PRIVATE "SHELL:-include stdlib.h")
endif()
target_link_libraries(alpha_assets PRIVATE xatlas)
if(ALPHAENGINE_BUILD_TESTS)
    target_link_libraries(alpha_tests PRIVATE xatlas)
endif()

# Ogg Vorbis and Opus — the audio codecs core/audio decodes and the cook
# step encodes (see cmake/audio_codecs.cmake), only for the engine's audio.
if(ALPHAENGINE_WITH_AUDIO)
    include(audio_codecs)
endif()

# The cook's processors compute in floating point, and a compiler that fuses
# a multiply and an add into one instruction (Clang's default on arm64, GCC
# and Clang wherever FMA is enabled) rounds differently from one that does
# not, so the same sources would cook to different bytes on different
# targets. The assets module and the libraries the cook runs (the mesh
# optimiser, the UV unwrapper and the audio encoders) are built without that
# contraction; MSVC contracts only under /fp:contract, which nothing sets. A
# library a game supplies as an installed package keeps its own flags.
if(NOT MSVC)
    foreach(contracted alpha_assets meshoptimizer xatlas vorbis opus)
        if(TARGET ${contracted})
            get_target_property(contracted_imported ${contracted} IMPORTED)
            get_target_property(contracted_alias ${contracted} ALIASED_TARGET)
            if(NOT contracted_imported AND NOT contracted_alias)
                target_compile_options(${contracted} PRIVATE -ffp-contract=off)
            endif()
        endif()
    endforeach()
endif()

# engine.cpp joins every subsystem's services, and on the shared engine MSVC
# gives each exported inline function of theirs a section of its own: a
# tools build has more of them than its default object format holds.
if(CMAKE_CXX_COMPILER_ID STREQUAL "MSVC")
    set_source_files_properties(${PROJECT_SOURCE_DIR}/runtime/engine.cpp PROPERTIES COMPILE_OPTIONS /bigobj)
endif()

# yojimbo — the UDP transport behind core/net (see cmake/networking.cmake),
# only for the engine's networking.
if(ALPHAENGINE_WITH_NETWORKING)
    include(networking)
endif()

# HarfBuzz — text shaping for every script, complex ones included (the
# joining forms of Arabic, the marks of Indic scripts), behind
# assets/text_shaping.hpp. Built as a static library on its own OpenType
# implementation alone: no FreeType, GLib, ICU or graphite, and no
# CoreText, Uniscribe or DirectWrite shaper, so it shapes the same on
# every platform; nor its subsetter, utilities or install rules, which a
# game's install would otherwise carry. Linked privately: only the assets
# module calls it.
set(HB_HAVE_FREETYPE OFF CACHE BOOL "" FORCE)
set(HB_HAVE_GLIB OFF CACHE BOOL "" FORCE)
set(HB_HAVE_ICU OFF CACHE BOOL "" FORCE)
set(HB_HAVE_GRAPHITE2 OFF CACHE BOOL "" FORCE)
set(HB_HAVE_CAIRO OFF CACHE BOOL "" FORCE)
set(HB_HAVE_GOBJECT OFF CACHE BOOL "" FORCE)
set(HB_HAVE_INTROSPECTION OFF CACHE BOOL "" FORCE)
set(HB_HAVE_CORETEXT OFF CACHE BOOL "" FORCE)
set(HB_HAVE_UNISCRIBE OFF CACHE BOOL "" FORCE)
set(HB_HAVE_GDI OFF CACHE BOOL "" FORCE)
set(HB_HAVE_DIRECTWRITE OFF CACHE BOOL "" FORCE)
set(HB_BUILD_UTILS OFF CACHE BOOL "" FORCE)
set(HB_BUILD_SUBSET OFF CACHE BOOL "" FORCE)
set(BUILD_FRAMEWORK OFF CACHE BOOL "" FORCE)
set(ALPHAENGINE_BUILD_SHARED_LIBS_SAVED ${BUILD_SHARED_LIBS})
set(BUILD_SHARED_LIBS OFF)
set(SKIP_INSTALL_ALL ON)
FetchContent_Declare(
    harfbuzz
    GIT_REPOSITORY https://github.com/harfbuzz/harfbuzz.git
    GIT_TAG 12.3.2
    GIT_SHALLOW TRUE
    SYSTEM
)
FetchContent_MakeAvailable(harfbuzz)
unset(SKIP_INSTALL_ALL)
set(BUILD_SHARED_LIBS ${ALPHAENGINE_BUILD_SHARED_LIBS_SAVED})
set_property(DIRECTORY ${harfbuzz_SOURCE_DIR} PROPERTY EXCLUDE_FROM_ALL TRUE)
# The engine's package carries the library and not its headers, which only
# the assets module's sources include: its include directory is the source
# tree's alone.
if(TARGET harfbuzz)
    get_target_property(alpha_harfbuzz_imported harfbuzz IMPORTED)
    if(NOT alpha_harfbuzz_imported)
        set_target_properties(harfbuzz PROPERTIES
            INTERFACE_INCLUDE_DIRECTORIES "$<BUILD_INTERFACE:${harfbuzz_SOURCE_DIR}/src>")
    endif()
endif()
target_link_libraries(alpha_assets PRIVATE harfbuzz)

# Yoga — the flexbox layout of UI documents (rendering_engine/ui/flex_layout.hpp).
# FetchContent only populates it (SOURCE_SUBDIR names a directory with no
# CMakeLists.txt): its own build turns warnings into errors and link-time
# optimisation on for every configuration, so the engine builds its sources
# as a small static library from an explicit file list instead, outside the
# first-party warning settings. Linked privately: only the renderer's UI
# module calls it, and its headers never reach the public API.
FetchContent_Declare(
    yoga
    GIT_REPOSITORY https://github.com/facebook/yoga.git
    GIT_TAG v3.2.1
    GIT_SHALLOW TRUE
    SOURCE_SUBDIR no-cmake
    SYSTEM
)
FetchContent_MakeAvailable(yoga)
if(NOT TARGET yogacore)
    add_library(yogacore STATIC
        ${yoga_SOURCE_DIR}/yoga/YGConfig.cpp
        ${yoga_SOURCE_DIR}/yoga/YGEnums.cpp
        ${yoga_SOURCE_DIR}/yoga/YGNode.cpp
        ${yoga_SOURCE_DIR}/yoga/YGNodeLayout.cpp
        ${yoga_SOURCE_DIR}/yoga/YGNodeStyle.cpp
        ${yoga_SOURCE_DIR}/yoga/YGPixelGrid.cpp
        ${yoga_SOURCE_DIR}/yoga/YGValue.cpp
        ${yoga_SOURCE_DIR}/yoga/algorithm/AbsoluteLayout.cpp
        ${yoga_SOURCE_DIR}/yoga/algorithm/Baseline.cpp
        ${yoga_SOURCE_DIR}/yoga/algorithm/Cache.cpp
        ${yoga_SOURCE_DIR}/yoga/algorithm/CalculateLayout.cpp
        ${yoga_SOURCE_DIR}/yoga/algorithm/FlexLine.cpp
        ${yoga_SOURCE_DIR}/yoga/algorithm/PixelGrid.cpp
        ${yoga_SOURCE_DIR}/yoga/config/Config.cpp
        ${yoga_SOURCE_DIR}/yoga/debug/AssertFatal.cpp
        ${yoga_SOURCE_DIR}/yoga/debug/Log.cpp
        ${yoga_SOURCE_DIR}/yoga/event/event.cpp
        ${yoga_SOURCE_DIR}/yoga/node/LayoutResults.cpp
        ${yoga_SOURCE_DIR}/yoga/node/Node.cpp)
    target_include_directories(yogacore SYSTEM PUBLIC $<BUILD_INTERFACE:${yoga_SOURCE_DIR}>)
    target_compile_features(yogacore PUBLIC cxx_std_20)
    set_target_properties(yogacore PROPERTIES POSITION_INDEPENDENT_CODE ON)
endif()
target_link_libraries(alpha_render PRIVATE yogacore)

# Lua 5.4 and sol2 — the embedded scripting behind runtime/scripting (the
# script host and lua_behavior).
#
# Lua comes from the Lua team's own repository, pinned by release tag. It
# ships no CMakeLists, so FetchContent only populates it and the engine
# builds the core and the standard libraries as a small static C library
# from an explicit file list: the stand-alone interpreter (lua.c), the
# test harness (ltests.c) and the one-file amalgamation (onelua.c) are left
# out. It is compiled as C, so a Lua error unwinds with longjmp and sol2
# turns C++ exceptions into Lua errors at every boundary. On POSIX systems
# LUA_USE_POSIX picks the POSIX variants of the few OS calls the standard
# libraries make (mkstemp rather than tmpnam, say). The FetchContent name
# is `lua`, so an offline build points FETCHCONTENT_SOURCE_DIR_LUA at a
# checkout.
#
# sol2 is header-only and pinned by release tag. Its own CMakeLists needs
# CMake 3.26 and only wraps the include/ directory in an interface target,
# so SOURCE_SUBDIR names that directory — which has no CMakeLists — and
# FetchContent only populates the sources (FETCHCONTENT_SOURCE_DIR_SOL2
# for an offline build).
#
# Neither is a usage requirement of the world module: the scripting
# implementation units are the only ones that include Lua or sol2, so the
# include directories and sol2's configuration go to those files alone, as
# source properties (set here because source properties apply to targets
# defined in the same directory), and the rest of the engine never parses
# them. Every one of those units gets the same sol2 configuration: all the
# safety checks on (argument and return types are checked, so a script
# passing the wrong type raises a Lua error rather than corrupting memory)
# and sol2's own error printing off (the engine logs script errors). MSVC
# needs /bigobj for the binding units' section count. GCC folds identical
# functions into one, among them sol2's field lookups for string literals of
# different lengths, and its optimised builds then report a read past the
# shorter literal, so the binding units are built without that folding. The
# engine builds without warnings-as-errors, and neither library adds any.
# Lua and sol2 are fetched only for the engine's scripting
# (ALPHAENGINE_WITH_SCRIPTING).
if(ALPHAENGINE_WITH_SCRIPTING)
    FetchContent_Declare(
        lua
        GIT_REPOSITORY https://github.com/lua/lua.git
        GIT_TAG v5.4.8
        GIT_SHALLOW TRUE
        SYSTEM
    )
    FetchContent_MakeAvailable(lua)
    add_library(lua STATIC
        ${lua_SOURCE_DIR}/lapi.c
        ${lua_SOURCE_DIR}/lauxlib.c
        ${lua_SOURCE_DIR}/lbaselib.c
        ${lua_SOURCE_DIR}/lcode.c
        ${lua_SOURCE_DIR}/lcorolib.c
        ${lua_SOURCE_DIR}/lctype.c
        ${lua_SOURCE_DIR}/ldblib.c
        ${lua_SOURCE_DIR}/ldebug.c
        ${lua_SOURCE_DIR}/ldo.c
        ${lua_SOURCE_DIR}/ldump.c
        ${lua_SOURCE_DIR}/lfunc.c
        ${lua_SOURCE_DIR}/lgc.c
        ${lua_SOURCE_DIR}/linit.c
        ${lua_SOURCE_DIR}/liolib.c
        ${lua_SOURCE_DIR}/llex.c
        ${lua_SOURCE_DIR}/lmathlib.c
        ${lua_SOURCE_DIR}/lmem.c
        ${lua_SOURCE_DIR}/loadlib.c
        ${lua_SOURCE_DIR}/lobject.c
        ${lua_SOURCE_DIR}/lopcodes.c
        ${lua_SOURCE_DIR}/loslib.c
        ${lua_SOURCE_DIR}/lparser.c
        ${lua_SOURCE_DIR}/lstate.c
        ${lua_SOURCE_DIR}/lstring.c
        ${lua_SOURCE_DIR}/lstrlib.c
        ${lua_SOURCE_DIR}/ltable.c
        ${lua_SOURCE_DIR}/ltablib.c
        ${lua_SOURCE_DIR}/ltm.c
        ${lua_SOURCE_DIR}/lundump.c
        ${lua_SOURCE_DIR}/lutf8lib.c
        ${lua_SOURCE_DIR}/lvm.c
        ${lua_SOURCE_DIR}/lzio.c)
    target_compile_definitions(lua PRIVATE
        $<$<NOT:$<PLATFORM_ID:Windows>>:LUA_USE_POSIX>
        $<$<C_COMPILER_ID:MSVC>:_CRT_SECURE_NO_WARNINGS>)
    target_link_libraries(alpha_world PRIVATE lua)

    FetchContent_Declare(
        sol2
        GIT_REPOSITORY https://github.com/ThePhD/sol2.git
        GIT_TAG v3.5.0
        GIT_SHALLOW TRUE
        SOURCE_SUBDIR include
        SYSTEM
    )
    FetchContent_MakeAvailable(sol2)

    set(ALPHAENGINE_SCRIPTING_SOURCES
        ${PROJECT_SOURCE_DIR}/runtime/scripting/ai_bindings.cpp
        ${PROJECT_SOURCE_DIR}/runtime/scripting/asset_bindings.cpp
        ${PROJECT_SOURCE_DIR}/runtime/scripting/component_bindings.cpp
        ${PROJECT_SOURCE_DIR}/runtime/scripting/content_bindings.cpp
        ${PROJECT_SOURCE_DIR}/runtime/scripting/crowd_bindings.cpp
        ${PROJECT_SOURCE_DIR}/runtime/scripting/event_bindings.cpp
        ${PROJECT_SOURCE_DIR}/runtime/scripting/gameplay_bindings.cpp
        ${PROJECT_SOURCE_DIR}/runtime/scripting/input_simulation_bindings.cpp
        ${PROJECT_SOURCE_DIR}/runtime/scripting/localization_bindings.cpp
        ${PROJECT_SOURCE_DIR}/runtime/scripting/lua_behavior.cpp
        ${PROJECT_SOURCE_DIR}/runtime/scripting/material_bindings.cpp
        ${PROJECT_SOURCE_DIR}/runtime/scripting/math_bindings.cpp
        ${PROJECT_SOURCE_DIR}/runtime/scripting/render_bindings.cpp
        ${PROJECT_SOURCE_DIR}/runtime/scripting/renderable_bindings.cpp
        ${PROJECT_SOURCE_DIR}/runtime/scripting/save_bindings.cpp
        ${PROJECT_SOURCE_DIR}/runtime/scripting/scene_bindings.cpp
        ${PROJECT_SOURCE_DIR}/runtime/scripting/settings_bindings.cpp
        ${PROJECT_SOURCE_DIR}/runtime/scripting/script_debugger.cpp
        ${PROJECT_SOURCE_DIR}/runtime/scripting/script_host.cpp
        ${PROJECT_SOURCE_DIR}/runtime/scripting/streaming_bindings.cpp
        ${PROJECT_SOURCE_DIR}/runtime/scripting/time_of_day_bindings.cpp
        ${PROJECT_SOURCE_DIR}/runtime/scripting/ui_bindings.cpp
        ${PROJECT_SOURCE_DIR}/runtime/scripting/wind_bindings.cpp
        ${PROJECT_SOURCE_DIR}/runtime/scripting/world_bindings.cpp)
    if(ALPHAENGINE_WITH_PHYSICS)
        list(APPEND ALPHAENGINE_SCRIPTING_SOURCES ${PROJECT_SOURCE_DIR}/runtime/scripting/navigation_bindings.cpp
            ${PROJECT_SOURCE_DIR}/runtime/scripting/physics_bindings.cpp)
    endif()
    if(ALPHAENGINE_WITH_AUDIO)
        list(APPEND ALPHAENGINE_SCRIPTING_SOURCES ${PROJECT_SOURCE_DIR}/runtime/scripting/audio_bindings.cpp)
    endif()
    if(ALPHAENGINE_WITH_NETWORKING)
        list(APPEND ALPHAENGINE_SCRIPTING_SOURCES ${PROJECT_SOURCE_DIR}/runtime/scripting/network_bindings.cpp)
    endif()
    alpha_system_include_options(ALPHAENGINE_SCRIPTING_OPTIONS ${sol2_SOURCE_DIR}/include ${lua_SOURCE_DIR})
    if(CMAKE_CXX_COMPILER_ID STREQUAL "MSVC")
        list(APPEND ALPHAENGINE_SCRIPTING_OPTIONS /bigobj)
    elseif(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
        list(APPEND ALPHAENGINE_SCRIPTING_OPTIONS -fno-ipa-icf)
    endif()
    set_source_files_properties(
        ${ALPHAENGINE_SCRIPTING_SOURCES}
        PROPERTIES
            COMPILE_DEFINITIONS "SOL_ALL_SAFETIES_ON=1;SOL_PRINT_ERRORS=0"
            COMPILE_OPTIONS "${ALPHAENGINE_SCRIPTING_OPTIONS}")
endif()

# doctest — header-only, fetched from upstream and pinned by release tag,
# behind the unit tests (tests/). Only its interface target is used: the
# tests, the examples, the prebuilt main (tests/main.cpp is the test
# runner's entry point) and the install rules are switched off. The
# FetchContent name is `doctest`, so an offline build points
# FETCHCONTENT_SOURCE_DIR_DOCTEST at a checkout.
if(ALPHAENGINE_BUILD_TESTS)
    set(DOCTEST_WITH_TESTS OFF CACHE BOOL "" FORCE)
    set(DOCTEST_WITH_MAIN_IN_STATIC_LIB OFF CACHE BOOL "" FORCE)
    set(DOCTEST_NO_INSTALL ON CACHE BOOL "" FORCE)
    FetchContent_Declare(
        doctest
        GIT_REPOSITORY https://github.com/doctest/doctest.git
        GIT_TAG v2.4.12
        GIT_SHALLOW TRUE
        SYSTEM
    )
    FetchContent_MakeAvailable(doctest)
    target_link_libraries(alpha_tests PRIVATE doctest::doctest)
    # The Vulkan headers alone (no loader): the tests of the backend's
    # device-free decisions (vk_negotiate) name Vulkan's types and constants.
    # The web build, which has no Vulkan backend, finds no Vulkan SDK.
    if(NOT EMSCRIPTEN)
        target_link_libraries(alpha_tests PRIVATE Vulkan::Headers)
    endif()
endif()

if(APPLE)
    target_link_libraries(alpha_platform PRIVATE "-framework CoreFoundation -framework IOKit -framework CoreVideo")
endif(APPLE)

# The fetched libraries' headers are system headers to the engine
# targets (-isystem, /external:I), so the first-party warning flags of
# alpha_target_settings report only first-party code. A target made by
# the dependency's own CMake carries plain include directories; listing
# them as system ones as well switches the include flag.
function(alpha_system_includes)
    foreach(dependency IN LISTS ARGN)
        get_target_property(aliased ${dependency} ALIASED_TARGET)
        if(aliased)
            set(dependency ${aliased})
        endif()
        # Each directory as the build tree sees it: an installed package's
        # imported targets give their directories as system ones already.
        get_target_property(directories ${dependency} INTERFACE_INCLUDE_DIRECTORIES)
        foreach(directory IN LISTS directories)
            set_property(TARGET ${dependency} APPEND PROPERTY
                INTERFACE_SYSTEM_INCLUDE_DIRECTORIES "$<BUILD_INTERFACE:${directory}>")
        endforeach()
    endforeach()
endfunction()
alpha_system_includes(${ALPHAENGINE_SDL_TARGET} glm::glm-header-only nlohmann_json::nlohmann_json ktx_read meshoptimizer
    harfbuzz)
if(ALPHAENGINE_WITH_VULKAN)
    alpha_system_includes(GPUOpen::VulkanMemoryAllocator)
endif()
if(ALPHAENGINE_WITH_TOOLS)
    alpha_system_includes(imgui)
endif()
if(ALPHAENGINE_BUILD_TESTS)
    alpha_system_includes(doctest::doctest)
endif()

# The export macro, and the shared engine (see cmake/shared_engine.cmake).
include(shared_engine)

# Every module's sources and links are in place: add the include checks.
alpha_add_module_include_checks()

# Link-time optimisation of the first-party code in Release: GCC's and
# Clang's -flto, MSVC's /GL with /LTCG, as CheckIPOSupported finds the
# toolchain able to (a static library of LTO objects is archived with the
# toolchain's LTO-aware archiver, gcc-ar or llvm-ar, which CMake picks).
# Only the engine's own targets are compiled for it: the fetched libraries
# (SDL3, Jolt, KTX, Lua, ImGui) stay ordinary objects, which an
# LTO link takes as they are, so their own flags and options never meet
# the engine's. A toolchain without support is reported and the build goes
# on without LTO; ALPHAENGINE_LTO=OFF turns it off. It is on by default
# only at the top level: the libraries' LTO objects need an LTO link, so a
# game that turns it on builds its own executable with
# INTERPROCEDURAL_OPTIMIZATION as well.
option(ALPHAENGINE_LTO "Link-time optimisation of the first-party targets in Release" ${PROJECT_IS_TOP_LEVEL})
if(ALPHAENGINE_LTO)
    include(CheckIPOSupported)
    check_ipo_supported(RESULT ALPHAENGINE_LTO_SUPPORTED OUTPUT ALPHAENGINE_LTO_OUTPUT LANGUAGES C CXX)
    if(ALPHAENGINE_LTO_SUPPORTED)
        foreach(target IN LISTS ALPHAENGINE_TARGETS ITEMS shader_registry)
            set_property(TARGET ${target} PROPERTY INTERPROCEDURAL_OPTIMIZATION_RELEASE ON)
        endforeach()
        # A game's executable links the LTO objects: alpha_add_game() links
        # it with LTO too.
        set_property(GLOBAL PROPERTY ALPHAENGINE_LTO_ENABLED ON)
    else()
        message(STATUS "Link-time optimisation is not supported by this toolchain; Release builds without it: "
            "${ALPHAENGINE_LTO_OUTPUT}")
    endif()
endif()

# The engine as an installable package a game finds with
# find_package(AlphaEngine): the install component `sdk` (see
# cmake/install_package.cmake), which a plain `cmake --install` leaves out.
# A build with the WebGPU backend makes none: Dawn's static library and the
# libraries it links are not part of the package. Nor does the web build:
# its host tools are the build machine's.
if(PROJECT_IS_TOP_LEVEL AND NOT ALPHAENGINE_WITH_WEBGPU AND NOT EMSCRIPTEN)
    set(alpha_install_package_default ON)
else()
    set(alpha_install_package_default OFF)
endif()
option(ALPHAENGINE_INSTALL_PACKAGE "Add the install rules of the engine's package (the sdk component)"
    ${alpha_install_package_default})
if(ALPHAENGINE_INSTALL_PACKAGE AND ALPHAENGINE_WITH_WEBGPU)
    message(FATAL_ERROR "ALPHAENGINE_INSTALL_PACKAGE: the engine's package does not carry the WebGPU backend's Dawn")
endif()
if(ALPHAENGINE_INSTALL_PACKAGE AND EMSCRIPTEN)
    message(FATAL_ERROR "ALPHAENGINE_INSTALL_PACKAGE: the web build makes no package of the engine")
endif()
if(ALPHAENGINE_INSTALL_PACKAGE)
    include(install_package)
endif()
