# SPDX-License-Identifier: MIT
# Copyright (c) 2015-2026 Tomislav Radanovic

# The engine's optional features, chosen when the engine is configured.
# Each is an option, on by default wherever the platform has it, so a
# build that sets none of them builds every subsystem:
#
#   ALPHAENGINE_WITH_PHYSICS    rigid bodies, colliders, characters and joints
#                               on Jolt Physics (runtime/physics, the
#                               rigidbody, collider, character controller and
#                               joint components, Lua's physics table)
#   ALPHAENGINE_WITH_AUDIO      the mixer and its device (core/audio,
#                               platform/audio_device, the audio source and
#                               listener components; SDL is configured
#                               without its audio subsystem, which leaves
#                               out its platform audio drivers), and the
#                               Ogg Vorbis and Opus codecs the mixer
#                               decodes and the cook encodes with
#                               (cmake/audio_codecs.cmake)
#   ALPHAENGINE_WITH_SCRIPTING  Lua scripting on Lua 5.4 and sol2
#                               (runtime/scripting, lua_behavior)
#   ALPHAENGINE_WITH_NETWORKING the UDP transport on yojimbo (core/net:
#                               reliable and unreliable messages over
#                               encrypted connections, with simulated
#                               network conditions;
#                               cmake/networking.cmake)
#   ALPHAENGINE_WITH_VULKAN     the Vulkan backend (and VMA)
#   ALPHAENGINE_WITH_D3D12      the Direct3D 12 backend (and D3D12MA);
#                               Windows only
#   ALPHAENGINE_WITH_METAL      the Metal backend (metal-cpp and
#                               SPIRV-Cross); Apple platforms only
#   ALPHAENGINE_WITH_TOOLS      the tools in the tools configurations
#                               (Debug and Development: ImGui, which a
#                               tool such as the editor draws with,
#                               hot reload, the validation layer, ...); off,
#                               every configuration builds as Release does,
#                               on the precompiled shader variants
#
# A feature that is off leaves its sources, its third-party libraries and
# the components and systems built on it out of the engine: a scene file's
# component of a feature the build lacks loads as a placeholder, and a
# script that calls into one raises a Lua error. In the shared form
# (ALPHAENGINE_SHARED, shared_engine.cmake) the library holds, and
# exports, only the code of the features the build has. With every GPU
# backend off the build has the null backend alone, which every build has
# (rendering_engine/gpu/backend/null/): an engine that runs headless only,
# a dedicated server's (alpha_add_game(... SERVER)), which needs no GPU
# library at build or run time.
#
# A game chooses them before it adds the engine, as cache entries on the
# command line or in a preset, or as variables of its own CMakeLists.txt:
#
#   set(ALPHAENGINE_WITH_PHYSICS OFF)
#   set(ALPHAENGINE_WITH_AUDIO OFF)
#   add_subdirectory(alpha)
#   alpha_add_game(MyGame PROJECT project.json FEATURES scripting)
#
# and alpha_add_game(... FEATURES ...) names the ones the game uses
# (AlphaEngineGame.cmake): the configure fails when the engine leaves one
# of them out, and the game's sources may not include the public API's
# header of an optional feature it does not name.
#
# The choices reach code through <alpha/config.hpp>, which this file
# writes into an include directory of alpha_core's, so the engine's modules
# and game code see the same values: ALPHA_WITH_<FEATURE> is 1 or 0 for
# each, and alpha::config holds them as constants. ALPHAENGINE_FEATURES
# lists the features this build has, by name (physics, audio, scripting,
# networking, vulkan, d3d12, metal, webgpu, tools); CMakePresets.json names the common sets.

set(ALPHAENGINE_FEATURE_NAMES physics audio scripting networking vulkan d3d12 metal webgpu tools)
set_property(GLOBAL PROPERTY ALPHAENGINE_FEATURE_NAMES "${ALPHAENGINE_FEATURE_NAMES}")

# The web build (Emscripten) has neither the network transport, which needs
# UDP sockets, nor the native GPU backends, nor the tools: it runs on the
# precompiled shader table in every configuration.
if(EMSCRIPTEN)
    set(alpha_feature_native_default OFF)
else()
    set(alpha_feature_native_default ON)
endif()
option(ALPHAENGINE_WITH_PHYSICS "Build rigid-body physics (Jolt Physics)" ON)
option(ALPHAENGINE_WITH_AUDIO "Build audio: the mixer, its device and the audio components" ON)
option(ALPHAENGINE_WITH_SCRIPTING "Build Lua scripting (Lua 5.4 and sol2)" ON)
option(ALPHAENGINE_WITH_NETWORKING "Build the network transport (yojimbo)" ${alpha_feature_native_default})
option(ALPHAENGINE_WITH_VULKAN "Build the Vulkan backend" ${alpha_feature_native_default})
if(WIN32)
    set(alpha_feature_d3d12_default ON)
else()
    set(alpha_feature_d3d12_default OFF)
endif()
if(APPLE)
    set(alpha_feature_metal_default ON)
else()
    set(alpha_feature_metal_default OFF)
endif()
option(ALPHAENGINE_WITH_D3D12 "Build the Direct3D 12 backend (Windows)" ${alpha_feature_d3d12_default})
option(ALPHAENGINE_WITH_METAL "Build the Metal backend (Apple platforms)" ${alpha_feature_metal_default})
# The WebGPU backend (cmake/webgpu.cmake): off by default on the desktop,
# where it runs on native Dawn, a second path to the same GPU that Dawn adds
# to the build, and on by default in the web build, where it is the
# browser's GPU.
if(EMSCRIPTEN)
    set(alpha_webgpu_default ON)
else()
    set(alpha_webgpu_default OFF)
endif()
option(ALPHAENGINE_WITH_WEBGPU "Build the WebGPU backend (native Dawn; the browser's WebGPU on the web)"
    ${alpha_webgpu_default})
option(ALPHAENGINE_WITH_TOOLS "Build the tools in the Debug and Development configurations"
    ${alpha_feature_native_default})

if(ALPHAENGINE_WITH_D3D12 AND NOT WIN32)
    message(FATAL_ERROR "ALPHAENGINE_WITH_D3D12: the Direct3D 12 backend builds on Windows only")
endif()
if(ALPHAENGINE_WITH_METAL AND NOT APPLE)
    message(FATAL_ERROR "ALPHAENGINE_WITH_METAL: the Metal backend builds for Apple platforms only")
endif()
if(EMSCRIPTEN)
    foreach(feature IN ITEMS NETWORKING VULKAN TOOLS)
        if(ALPHAENGINE_WITH_${feature})
            message(FATAL_ERROR "ALPHAENGINE_WITH_${feature}: the web build (Emscripten) does not have it")
        endif()
    endforeach()
endif()
if(NOT ALPHAENGINE_WITH_VULKAN AND NOT ALPHAENGINE_WITH_D3D12 AND NOT ALPHAENGINE_WITH_METAL
   AND NOT ALPHAENGINE_WITH_WEBGPU)
    message(STATUS "Every GPU backend is off: the engine runs headless only, on the null backend")
endif()

set(ALPHAENGINE_FEATURES "")
foreach(feature IN LISTS ALPHAENGINE_FEATURE_NAMES)
    string(TOUPPER "${feature}" upper)
    if(ALPHAENGINE_WITH_${upper})
        list(APPEND ALPHAENGINE_FEATURES ${feature})
        set(ALPHA_WITH_${upper} 1)
    else()
        set(ALPHA_WITH_${upper} 0)
    endif()
endforeach()
# Whether the engine starts threads of its own (the job pool's workers and
# the I/O thread): everywhere but a web build without WebAssembly threads,
# which runs jobs inline and serves I/O between frames. A threaded web build
# runs its threads on a pool of web workers made as the page loads
# (cmake/web.cmake), since a thread made later starts only once the browser's
# main thread yields; the engine starts no more threads than the pool holds
# (ALPHA_THREAD_LIMIT).
set(ALPHA_THREAD_LIMIT 0)
if(EMSCRIPTEN)
    option(ALPHAENGINE_WEB_THREADS
        "Build for the web with WebAssembly threads, for a cross-origin-isolated page (OFF: single-threaded)" ON)
    set(ALPHAENGINE_WEB_THREAD_POOL 8 CACHE STRING
        "The web workers a threaded web build makes as its page loads, for the engine's threads")
    if(NOT ALPHAENGINE_WEB_THREAD_POOL MATCHES "^[0-9]+$" OR ALPHAENGINE_WEB_THREAD_POOL LESS 2)
        message(FATAL_ERROR "ALPHAENGINE_WEB_THREAD_POOL: at least 2 (the I/O thread and a job worker)")
    endif()
    if(ALPHAENGINE_WEB_THREADS)
        set(ALPHA_WITH_THREADS 1)
        set(ALPHA_THREAD_LIMIT ${ALPHAENGINE_WEB_THREAD_POOL})
    else()
        set(ALPHA_WITH_THREADS 0)
    endif()
else()
    set(ALPHA_WITH_THREADS 1)
endif()
list(JOIN ALPHAENGINE_FEATURES ", " alpha_features_text)
message(STATUS "AlphaEngine features: ${alpha_features_text}")
# The project that adds the engine reads them as ALPHAENGINE_FEATURES, and
# alpha_add_game() in the game's scope.
set(ALPHAENGINE_FEATURES "${ALPHAENGINE_FEATURES}" CACHE INTERNAL "The engine features this build has")
set_property(GLOBAL PROPERTY ALPHAENGINE_FEATURES "${ALPHAENGINE_FEATURES}")

# The public API's header of each optional feature, which a game that
# leaves the feature out may not include (relative to the source root).
set_property(GLOBAL PROPERTY ALPHAENGINE_FEATURE_HEADERS
    "physics=app/include/alpha/physics.hpp"
    "audio=app/include/alpha/audio.hpp"
    "scripting=app/include/alpha/scripting.hpp"
    "networking=app/include/alpha/networking.hpp")

# Writes <alpha/config.hpp> into `directory`.
function(alpha_write_feature_config directory)
    configure_file("${PROJECT_SOURCE_DIR}/cmake/config.hpp.in" "${directory}/alpha/config.hpp" @ONLY)
endfunction()
