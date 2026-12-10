# SPDX-License-Identifier: MIT
# Copyright (c) 2015-2026 Tomislav Radanovic

# The WebGPU backend's implementation of webgpu.h (rendering_engine/gpu/
# backend/webgpu/): native Dawn on the desktop, fetched from source and
# pinned, with the dependencies its Vulkan, Direct3D 12 and Metal backends
# and Tint need, each fetched from its GitHub repository at the revision
# Dawn's DEPS file pins (Abseil at the release matching it), so the build
# reaches no host but GitHub. Dawn's own fetch script, which reads DEPS
# and clones from Chromium's Git servers, stays off.
#
# Dawn builds as one static library, webgpu_dawn, which alpha_rhi links
# privately; its Vulkan backend loads the Vulkan loader at run time, so the
# build links no loader for it. Dawn's tests, samples, command-line tools,
# OpenGL backends and protobuf are left out.
#
# A game that brings its own Dawn declares the FetchContent name `dawn`
# (and the names below) before adding the engine, as with the other
# third-party libraries.
#
# The web build (Emscripten) runs on the browser's WebGPU through
# emdawnwebgpu, Dawn's webgpu.h for Emscripten: the port Emscripten carries,
# which downloads the release it pins from GitHub and checks its hash. Its
# programs link the page's request of the device (web/webgpu.js), and its
# shaders are the table's WGSL, which the host alpha_shaderc, built with the
# WebGPU backend, writes (cmake/web.cmake).

if(EMSCRIPTEN)
    target_compile_options(alpha_rhi PRIVATE --use-port=emdawnwebgpu)
    target_link_options(alpha_rhi INTERFACE
        --use-port=emdawnwebgpu
        "SHELL:--js-library \"${CMAKE_CURRENT_LIST_DIR}/web/webgpu.js\"")
    return()
endif()

include(FetchContent)

# Fetches <name> from <repository> at <revision> without adding it to the
# build (its source directory is <name>_SOURCE_DIR), for Dawn to find
# through the directory variables it reads.
function(_alpha_fetch_dawn_dependency name repository revision)
    FetchContent_Declare(${name}
        GIT_REPOSITORY ${repository}
        GIT_TAG ${revision}
        GIT_SUBMODULES ""
        # Nothing to add: Dawn adds what it uses from the source directory.
        SOURCE_SUBDIR alpha-not-a-cmake-project
        SYSTEM)
    FetchContent_MakeAvailable(${name})
    set(${name}_SOURCE_DIR "${${name}_SOURCE_DIR}" PARENT_SCOPE)
endfunction()

_alpha_fetch_dawn_dependency(dawn_abseil https://github.com/abseil/abseil-cpp.git 20260817.0)
_alpha_fetch_dawn_dependency(dawn_spirv_headers https://github.com/KhronosGroup/SPIRV-Headers.git
    50184103b19027f5c7080060712d6a9470cf59ee)
_alpha_fetch_dawn_dependency(dawn_spirv_tools https://github.com/KhronosGroup/SPIRV-Tools.git
    8903ea3e94370b9341cfe7c95a8274b3ae783b1b)
_alpha_fetch_dawn_dependency(dawn_vulkan_headers https://github.com/KhronosGroup/Vulkan-Headers.git
    d277a0a3cda9c682708c93279f0c72cd6b0ae3f3)
_alpha_fetch_dawn_dependency(dawn_vulkan_utility_libraries https://github.com/KhronosGroup/Vulkan-Utility-Libraries.git
    9f11befc94670d692521529fad93429655dd4083)
_alpha_fetch_dawn_dependency(dawn_webgpu_headers https://github.com/webgpu-native/webgpu-headers.git
    a1dc77409bb2b8bd80540cbf4b8db219e123e909)
# Dawn's code generators are Python with Jinja2 and MarkupSafe; their pure
# Python packages are used from the source trees.
_alpha_fetch_dawn_dependency(dawn_jinja2 https://github.com/pallets/jinja.git 3.1.6)
_alpha_fetch_dawn_dependency(dawn_markupsafe https://github.com/pallets/markupsafe.git 3.0.2)

set(DAWN_FETCH_DEPENDENCIES OFF CACHE BOOL "" FORCE)
set(DAWN_ABSEIL_DIR "${dawn_abseil_SOURCE_DIR}" CACHE PATH "" FORCE)
set(DAWN_SPIRV_HEADERS_DIR "${dawn_spirv_headers_SOURCE_DIR}" CACHE PATH "" FORCE)
set(DAWN_SPIRV_TOOLS_DIR "${dawn_spirv_tools_SOURCE_DIR}" CACHE PATH "" FORCE)
set(DAWN_VULKAN_HEADERS_DIR "${dawn_vulkan_headers_SOURCE_DIR}" CACHE PATH "" FORCE)
set(DAWN_VULKAN_UTILITY_LIBRARIES_DIR "${dawn_vulkan_utility_libraries_SOURCE_DIR}" CACHE PATH "" FORCE)
set(DAWN_WEBGPU_HEADERS_DIR "${dawn_webgpu_headers_SOURCE_DIR}" CACHE PATH "" FORCE)
set(DAWN_JINJA2_DIR "${dawn_jinja2_SOURCE_DIR}/src/jinja2" CACHE PATH "" FORCE)
set(DAWN_MARKUPSAFE_DIR "${dawn_markupsafe_SOURCE_DIR}/src/markupsafe" CACHE PATH "" FORCE)

set(DAWN_BUILD_MONOLITHIC_LIBRARY STATIC CACHE STRING "" FORCE)
set(DAWN_BUILD_SAMPLES OFF CACHE BOOL "" FORCE)
set(DAWN_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(DAWN_BUILD_BENCHMARKS OFF CACHE BOOL "" FORCE)
set(DAWN_BUILD_PROTOBUF OFF CACHE BOOL "" FORCE)
set(DAWN_BUILD_NODE_BINDINGS OFF CACHE BOOL "" FORCE)
set(DAWN_ENABLE_INSTALL OFF CACHE BOOL "" FORCE)
set(DAWN_USE_GLFW OFF CACHE BOOL "" FORCE)
set(DAWN_USE_WAYLAND OFF CACHE BOOL "" FORCE)
set(DAWN_ENABLE_DESKTOP_GL OFF CACHE BOOL "" FORCE)
set(DAWN_ENABLE_OPENGLES OFF CACHE BOOL "" FORCE)
set(DAWN_ENABLE_D3D11 OFF CACHE BOOL "" FORCE)
set(DAWN_ENABLE_NULL OFF CACHE BOOL "" FORCE)
set(DAWN_ENABLE_SWIFTSHADER OFF CACHE BOOL "" FORCE)
set(DAWN_WERROR OFF CACHE BOOL "" FORCE)
set(TINT_BUILD_CMD_TOOLS OFF CACHE BOOL "" FORCE)
set(TINT_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(TINT_BUILD_BENCHMARKS OFF CACHE BOOL "" FORCE)
set(TINT_BUILD_FUZZERS OFF CACHE BOOL "" FORCE)
set(TINT_BUILD_GLSL_WRITER OFF CACHE BOOL "" FORCE)
set(TINT_BUILD_GLSL_VALIDATOR OFF CACHE BOOL "" FORCE)
# SPIR-V in (a tools build hands Dawn the SPIR-V it compiles at run time)
# and WGSL out (alpha_shaderc translates the table's variants to WGSL).
set(TINT_BUILD_SPV_READER ON CACHE BOOL "" FORCE)
set(TINT_BUILD_WGSL_WRITER ON CACHE BOOL "" FORCE)
# No C++20 module interface of webgpu_cpp: the engine includes the C API,
# and GCC's CMake support cannot scan modules.
set(DAWN_SUPPORTS_CXX_MODULES OFF CACHE INTERNAL "" FORCE)
# The X11 surface Dawn presents to on Linux, from SDL's window.
if(UNIX AND NOT APPLE)
    set(DAWN_USE_X11 ON CACHE BOOL "" FORCE)
endif()

# The engine's find_package(Vulkan) already defined Vulkan::Headers, from the
# Vulkan SDK, which Dawn takes in place of its own and may be older than
# Dawn's Vulkan backend needs: the pinned headers come first on its path.
# They are newer than any SDK's the engine supports, which compiles against
# them unchanged.
if(TARGET Vulkan::Headers)
    set_property(TARGET Vulkan::Headers PROPERTY INTERFACE_INCLUDE_DIRECTORIES
        "${dawn_vulkan_headers_SOURCE_DIR}/include")
endif()

FetchContent_Declare(dawn
    GIT_REPOSITORY https://github.com/google/dawn.git
    GIT_TAG v20261120.121236
    GIT_SHALLOW TRUE
    GIT_SUBMODULES ""
    SYSTEM)
FetchContent_MakeAvailable(dawn)

target_link_libraries(alpha_rhi PRIVATE webgpu_dawn)
# Tint's API, which webgpu_dawn holds, by its headers' paths in Dawn's tree.
target_include_directories(alpha_rhi SYSTEM PRIVATE "${dawn_SOURCE_DIR}")
