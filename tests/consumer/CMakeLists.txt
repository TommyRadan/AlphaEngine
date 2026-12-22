# SPDX-License-Identifier: MIT
# Copyright (c) 2015-2026 Tomislav Radanovic

# Minimal games built against the engine as a subproject, the way a game
# repository with AlphaEngine as a git submodule builds: it adds the
# engine with add_subdirectory() and defines each game with
# alpha_add_game() (cmake/AlphaEngineGame.cmake). There are two, each in a
# directory of its own laid out as a game's repository is, with its
# project.json and content/:
#
#   lua_game/     scene files and Lua scripts alone, no native code
#   native_game/  a game module in C++ against the public API (src/)
#   plugins/      a plugin, consumer_greeter, outside any game's
#                 directory (cmake/plugins.cmake): a game module, a
#                 settings section, content and a game module library,
#                 which the native game and the module library game name
#                 in their PLUGINS
#   module_game/  the native game's module built as a game module
#                 library (alpha_add_game_module()), run by a runner with
#                 no sources of its own whose project names the library:
#                 loaded from beside it with the shared engine
#                 (ALPHAENGINE_SHARED), linked into it with the static
#                 engine, from the same sources
#   web_input/    in the web build alone, a scene whose script logs the
#                 browser's input and lifecycle events, which
#                 scripts/run_web_game.mjs --input drives (input.json)
#
# and a tool built through the engine's tools contract, as an editor is,
# in the tools configurations (Debug, Development) of the static or the
# shared engine:
#
#   tool/         a runtime::tool against AlphaEngine::tools, its
#                 executable (alpha_add_game(... NO_MAIN)) running the Lua
#                 game's project, and its unit tests, which link the tools
#                 API without AlphaEngine::Engine
#
# The engine's features are the configure's to choose
# (ALPHAENGINE_WITH_<FEATURE>, cmake/features.cmake): CI builds them with
# every feature and with physics, audio and Lua scripting left out. The
# Lua game is built when the engine has scripting, and both games say
# which features they use (alpha_add_game(... FEATURES ...)).
#
# Every project allows the reduced lit path (graphics.reduced_lit_path),
# which its game takes in headless Chromium: SwiftShader's WebGPU device
# has 16 sampled textures per shader stage, fewer than the full path needs.
#
# Each game is packaged with alpha_package_game() (cmake/packaging.cmake).
# CI configures, builds, runs and packages them on every platform (the
# consumer job in .github/workflows/ci.yml), which shows that the engine
# builds inside another project, leaves the game's own build settings
# alone, that each game runs its startup scene, and that its package runs
# wherever it is unpacked, with no shader compiler:
#
#   cmake -S tests/consumer -B build-consumer -G Ninja -DCMAKE_BUILD_TYPE=Release
#   cmake --build build-consumer
#   build-consumer/bin/lua_game/alpha_consumer_lua --frames 60
#   build-consumer/bin/native_game/alpha_consumer_native --frames 60
#   build-consumer/bin/module_game/alpha_consumer_runner --frames 60
#   cmake --build build-consumer --target package
#   (build-consumer/packages/alpha_consumer-0.0.1-<system>-alpha_consumer_{lua,native,runner}.zip)
#
# and, configured with -DCMAKE_BUILD_TYPE=Development (or Debug):
#
#   build-consumer/bin/lua_game/alpha_consumer_tool_tests
#   build-consumer/bin/lua_game/alpha_consumer_tool --frames 60
#
# (the tool written beside the Lua game, whose project it runs).
#
# ALPHAENGINE_ROOT names the engine's source tree, the repository root
# this directory is in by default.
#
# Before its project() call it includes the engine's
# AlphaEnginePreProject.cmake, as a top-level game does, which lists
# Development among a multi-config generator's configurations.
#
# With CONSUMER_FIND_PACKAGE on, the games find the engine with
# find_package(AlphaEngine) instead, as a game built against a prebuilt
# engine does: an installed package (cmake/install_package.cmake) on
# CMAKE_PREFIX_PATH, or the source tree ALPHAENGINE_BASE (environment or
# cache) names, which the source tree's cmake/AlphaEngineConfig.cmake adds
# to the build. CI builds them against a package installed from the engine
# with its sources removed (the package job in .github/workflows/ci.yml):
#
#   cmake --install <engine build> --component sdk --prefix <package>
#   cmake -S tests/consumer -B build-consumer -G Ninja -DCMAKE_BUILD_TYPE=Release \
#       -DCONSUMER_FIND_PACKAGE=ON -DCMAKE_PREFIX_PATH=<package>

cmake_minimum_required(VERSION 3.25)

option(CONSUMER_FIND_PACKAGE "Find the engine with find_package(AlphaEngine) instead of adding its sources" OFF)
# The engine's settings that take effect only before project(), from the
# source tree the games add, or from the source tree or the package
# find_package() finds.
if(CONSUMER_FIND_PACKAGE)
    find_file(CONSUMER_ENGINE_PRE_PROJECT AlphaEnginePreProject.cmake
        HINTS $ENV{ALPHAENGINE_BASE} ${ALPHAENGINE_BASE} ${CMAKE_PREFIX_PATH}
        PATH_SUFFIXES cmake lib/cmake/AlphaEngine
        NO_DEFAULT_PATH REQUIRED)
    include("${CONSUMER_ENGINE_PRE_PROJECT}")
else()
    set(ALPHAENGINE_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../.." CACHE PATH "The engine's source tree")
    include("${ALPHAENGINE_ROOT}/cmake/AlphaEnginePreProject.cmake")
endif()

project(alpha_consumer CXX)

# The game's own configurations, which the engine must leave as they are
# (with Development among a multi-config generator's, from
# AlphaEnginePreProject.cmake), and output directory, under which each game's executable goes in a
# directory of its own beside its project.json (the tool's beside the Lua
# game's, whose project it runs).
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
set(consumer_build_type "${CMAKE_BUILD_TYPE}")
set(consumer_configuration_types "${CMAKE_CONFIGURATION_TYPES}")

if(CONSUMER_FIND_PACKAGE)
    find_package(AlphaEngine 0.1 REQUIRED HINTS $ENV{ALPHAENGINE_BASE} ${ALPHAENGINE_BASE})
    message(STATUS "AlphaEngine ${AlphaEngine_VERSION}: ${AlphaEngine_DIR}")
else()
    add_subdirectory("${ALPHAENGINE_ROOT}" alpha)
endif()
# The engine is new enough for the game, and says which version it is.
alpha_require_engine_version(0.1)
if(NOT ALPHAENGINE_VERSION MATCHES "^[0-9]+\\.[0-9]+\\.[0-9]+$")
    message(FATAL_ERROR "The engine gives no version (ALPHAENGINE_VERSION is '${ALPHAENGINE_VERSION}')")
endif()

if(NOT "${CMAKE_BUILD_TYPE}" STREQUAL "${consumer_build_type}")
    message(FATAL_ERROR "The engine changed the game's build type from '${consumer_build_type}' "
        "to '${CMAKE_BUILD_TYPE}'")
endif()
get_property(consumer_multi_config GLOBAL PROPERTY GENERATOR_IS_MULTI_CONFIG)
if(consumer_multi_config AND NOT "Development" IN_LIST CMAKE_CONFIGURATION_TYPES)
    message(FATAL_ERROR "AlphaEnginePreProject.cmake left Development out of the configurations "
        "('${CMAKE_CONFIGURATION_TYPES}')")
endif()
if(NOT "${CMAKE_CONFIGURATION_TYPES}" STREQUAL "${consumer_configuration_types}")
    message(FATAL_ERROR "The engine changed the game's configurations from '${consumer_configuration_types}' "
        "to '${CMAKE_CONFIGURATION_TYPES}'")
endif()
# The contract's targets and alpha_add_game() are there, and what the
# engine builds only at the top level is not.
foreach(target IN ITEMS AlphaEngine::Engine AlphaEngine::cook AlphaEngine::shaderc)
    if(NOT TARGET ${target})
        message(FATAL_ERROR "The engine defines no ${target}")
    endif()
endforeach()
foreach(target IN ITEMS AlphaEngine alpha_tests)
    if(TARGET ${target})
        message(FATAL_ERROR "The engine defines ${target} as a subproject")
    endif()
endforeach()
# The engine's built-in content, which a game's package cooks what it uses of.
get_target_property(consumer_engine_content AlphaEngine::Engine ALPHAENGINE_ENGINE_CONTENT_DIR)
if(NOT IS_DIRECTORY "${consumer_engine_content}")
    message(FATAL_ERROR "AlphaEngine::Engine names no engine content directory (got '${consumer_engine_content}')")
endif()

foreach(command IN ITEMS alpha_add_game alpha_add_game_module alpha_package_game alpha_target_settings
    alpha_windows_manifest)
    if(NOT COMMAND ${command})
        message(FATAL_ERROR "The engine defines no ${command}()")
    endif()
endforeach()
# The scripts a game's checks run, from the engine's sources or the
# package alike.
foreach(script IN ITEMS record_shader_variants.py compare_capture.py)
    if(NOT EXISTS "${ALPHAENGINE_SCRIPTS_DIR}/${script}")
        message(FATAL_ERROR "The engine's scripts directory ('${ALPHAENGINE_SCRIPTS_DIR}') holds no ${script}")
    endif()
endforeach()

# The engine says which features it has: each GPU backend it builds (a
# build with none, a dedicated server's, has the null backend alone).
foreach(backend IN ITEMS vulkan d3d12 metal)
    string(TOUPPER "${backend}" option)
    if(ALPHAENGINE_WITH_${option} AND NOT "${backend}" IN_LIST ALPHAENGINE_FEATURES)
        message(FATAL_ERROR "The engine builds ${backend} and names no ${backend} among its features "
            "('${ALPHAENGINE_FEATURES}')")
    endif()
endforeach()
if(NOT ALPHAENGINE_WITH_PHYSICS AND TARGET Jolt)
    message(FATAL_ERROR "The engine has no physics and builds Jolt all the same")
endif()

# The plugins the games name (alpha_add_game(... PLUGINS)) are looked for
# here, after each game's own plugins/ directory (cmake/plugins.cmake).
list(APPEND ALPHAENGINE_PLUGIN_PATH "${CMAKE_CURRENT_SOURCE_DIR}/plugins")
foreach(command IN ITEMS alpha_add_plugin alpha_add_plugin_directory)
    if(NOT COMMAND ${command})
        message(FATAL_ERROR "The engine defines no ${command}()")
    endif()
endforeach()

if("scripting" IN_LIST ALPHAENGINE_FEATURES)
    add_subdirectory(lua_game)
    # The browser's input, driven in headless Chromium (web_input/input.json).
    if(EMSCRIPTEN)
        add_subdirectory(web_input)
    endif()
endif()
add_subdirectory(native_game)
# The tool, in a single-config build of a tools configuration, against
# the static or the shared engine, with the tools and, for the Lua game's
# project it runs, scripting; and only from the engine's sources, since an
# installed package (CONSUMER_FIND_PACKAGE) carries no tools contract.
if(consumer_build_type MATCHES "^(Debug|Development)$"
   AND "tools" IN_LIST ALPHAENGINE_FEATURES AND "scripting" IN_LIST ALPHAENGINE_FEATURES
   AND (NOT CONSUMER_FIND_PACKAGE OR TARGET alpha_tools_api))
    foreach(target IN ITEMS AlphaEngine::tools AlphaEngine::imgui)
        if(NOT TARGET ${target})
            message(FATAL_ERROR "The engine defines no ${target}")
        endif()
    endforeach()
    get_target_property(consumer_tools_enabled AlphaEngine::tools ALPHAENGINE_TOOLS_ENABLED)
    if(NOT consumer_tools_enabled MATCHES "Debug,Development")
        message(FATAL_ERROR "AlphaEngine::tools names no tools gate (got '${consumer_tools_enabled}')")
    endif()
    add_subdirectory(tool)
endif()
# The native game's module from a game module library, through a runner
# with no sources of its own, with the shared or the static engine.
add_subdirectory(module_game)
