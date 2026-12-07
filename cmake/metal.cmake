# SPDX-License-Identifier: MIT
# Copyright (c) 2015-2026 Tomislav Radanovic

# The Metal backend (rendering_engine/gpu/backend/metal/), built for Apple
# platforms only, with ALPHAENGINE_WITH_METAL (cmake/features.cmake). It calls Metal through Apple's metal-cpp, a header-only
# C++ wrapper under the Apache-2.0 licence, fetched as Apple publishes it
# and checked against its SHA-256; its headers are system headers to the
# engine, like every fetched library's. alpha_rhi links the Metal,
# QuartzCore and Foundation frameworks; ALPHA_WITH_METAL (<alpha/config.hpp>)
# tells the backend dispatch (rendering_engine/gpu/factory.cpp) that the
# backend is there.
#
# The backend translates the engine's SPIR-V to the Metal Shading
# Language with SPIRV-Cross (its core, GLSL and MSL libraries): the Vulkan
# SDK's, which the LunarG SDK on macOS ships, when it translates task and
# mesh stages to object and mesh functions (from SDK 1.4.304), or else the
# release pinned here, fetched and built.

if(NOT APPLE)
    return()
endif()

set(ALPHAENGINE_METAL_CPP_URL "https://developer.apple.com/metal/cpp/files/metal-cpp_macOS15_iOS18.zip")
set(ALPHAENGINE_METAL_CPP_SHA256 "0433df1e0ab13c2b0becbd78665071e3fa28381e9714a3fce28a497892b8a184")

FetchContent_Declare(
    metal_cpp
    URL ${ALPHAENGINE_METAL_CPP_URL}
    URL_HASH SHA256=${ALPHAENGINE_METAL_CPP_SHA256}
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
    SYSTEM
)
FetchContent_MakeAvailable(metal_cpp)

target_include_directories(alpha_rhi SYSTEM PRIVATE ${metal_cpp_SOURCE_DIR})
target_link_libraries(alpha_rhi PRIVATE "-framework Metal" "-framework QuartzCore" "-framework Foundation"
                                        "-framework CoreGraphics")

set(ALPHAENGINE_SPIRV_CROSS_TAG "vulkan-sdk-1.4.304.0")

set(alpha_spirv_cross_roots)
if(DEFINED ENV{VULKAN_SDK})
    list(APPEND alpha_spirv_cross_roots "$ENV{VULKAN_SDK}")
endif()
foreach(include_dir IN LISTS Vulkan_INCLUDE_DIRS)
    get_filename_component(root "${include_dir}" DIRECTORY)
    list(APPEND alpha_spirv_cross_roots "${root}")
endforeach()
find_path(ALPHAENGINE_SPIRV_CROSS_INCLUDE_DIR spirv_msl.hpp
    PATHS ${alpha_spirv_cross_roots}
    PATH_SUFFIXES include/spirv_cross
    NO_DEFAULT_PATH NO_CACHE)
set(alpha_spirv_cross_libraries)
foreach(part IN ITEMS msl glsl core)
    find_library(ALPHAENGINE_SPIRV_CROSS_${part} spirv-cross-${part}
        PATHS ${alpha_spirv_cross_roots}
        PATH_SUFFIXES lib
        NO_DEFAULT_PATH NO_CACHE)
    if(ALPHAENGINE_SPIRV_CROSS_${part})
        list(APPEND alpha_spirv_cross_libraries "${ALPHAENGINE_SPIRV_CROSS_${part}}")
    endif()
endforeach()

# An SDK's SPIRV-Cross that predates mesh shaders declares no helper for
# their outputs.
set(alpha_spirv_cross_meshes FALSE)
if(ALPHAENGINE_SPIRV_CROSS_INCLUDE_DIR)
    file(STRINGS "${ALPHAENGINE_SPIRV_CROSS_INCLUDE_DIR}/spirv_msl.hpp" alpha_spirv_cross_mesh_helper
        REGEX "SPVFuncImplSetMeshOutputsEXT")
    if(alpha_spirv_cross_mesh_helper)
        set(alpha_spirv_cross_meshes TRUE)
    endif()
endif()

if(ALPHAENGINE_SPIRV_CROSS_INCLUDE_DIR AND ALPHAENGINE_SPIRV_CROSS_msl AND ALPHAENGINE_SPIRV_CROSS_glsl AND
   ALPHAENGINE_SPIRV_CROSS_core AND alpha_spirv_cross_meshes)
    message(STATUS "SPIRV-Cross: the Vulkan SDK's, ${ALPHAENGINE_SPIRV_CROSS_INCLUDE_DIR}")
    target_include_directories(alpha_rhi SYSTEM PRIVATE "${ALPHAENGINE_SPIRV_CROSS_INCLUDE_DIR}")
    target_link_libraries(alpha_rhi PRIVATE ${alpha_spirv_cross_libraries})
else()
    if(ALPHAENGINE_SPIRV_CROSS_INCLUDE_DIR AND NOT alpha_spirv_cross_meshes)
        message(STATUS "SPIRV-Cross: the Vulkan SDK's translates no mesh shaders")
    endif()
    message(STATUS "SPIRV-Cross: fetching ${ALPHAENGINE_SPIRV_CROSS_TAG}")
    set(SPIRV_CROSS_CLI OFF CACHE BOOL "" FORCE)
    set(SPIRV_CROSS_ENABLE_TESTS OFF CACHE BOOL "" FORCE)
    set(SPIRV_CROSS_ENABLE_HLSL OFF CACHE BOOL "" FORCE)
    set(SPIRV_CROSS_ENABLE_CPP OFF CACHE BOOL "" FORCE)
    set(SPIRV_CROSS_ENABLE_REFLECT OFF CACHE BOOL "" FORCE)
    set(SPIRV_CROSS_ENABLE_C_API OFF CACHE BOOL "" FORCE)
    set(SPIRV_CROSS_ENABLE_UTIL OFF CACHE BOOL "" FORCE)
    set(SPIRV_CROSS_SKIP_INSTALL ON CACHE BOOL "" FORCE)
    FetchContent_Declare(
        spirv_cross
        GIT_REPOSITORY https://github.com/KhronosGroup/SPIRV-Cross.git
        GIT_TAG ${ALPHAENGINE_SPIRV_CROSS_TAG}
        GIT_SHALLOW TRUE
        SYSTEM
    )
    FetchContent_MakeAvailable(spirv_cross)
    set_property(DIRECTORY ${spirv_cross_SOURCE_DIR} PROPERTY EXCLUDE_FROM_ALL TRUE)
    target_include_directories(alpha_rhi SYSTEM PRIVATE ${spirv_cross_SOURCE_DIR})
    target_link_libraries(alpha_rhi PRIVATE spirv-cross-msl spirv-cross-glsl spirv-cross-core)
endif()
