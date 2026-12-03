# SPDX-License-Identifier: MIT
# Copyright (c) 2015-2026 Tomislav Radanovic

# DXC, the DirectX Shader Compiler: HLSL to SPIR-V for the Vulkan backend
# (and DXIL for a Direct3D 12 one). The engine compiles through its
# library, libdxcompiler, which rendering_engine/gpu/shader_compiler_dxc.cpp
# loads at run time (dlopen / LoadLibrary) rather than linking: nothing is
# resolved against it when the executable starts, so a build that never
# compiles a shader at run time does not need it at all.
#
# ALPHAENGINE_DXC picks where it comes from:
#   auto   the Vulkan SDK's DXC when the SDK has one (the LunarG SDK on
#          Windows and macOS does), else the pinned release below;
#   sdk    the Vulkan SDK's DXC, failing the configure without it;
#   fetch  the pinned release, a prebuilt Linux x86-64 archive from
#          Microsoft's GitHub releases, checked against its SHA-256.
# The pinned release covers the Linux distributions' Vulkan packages
# (libvulkan-dev), which ship no DXC.
#
# Outputs:
#   ALPHAENGINE_DXC_INCLUDE_DIR  the directory holding dxc/dxcapi.h
#   ALPHAENGINE_DXC_LIBRARY      the shared library to load, as found
#   alpha_dxc_runtime            a target copying that library beside the
#                                engine's executables, where alpha_shaderc
#                                is built (and the install rule in
#                                cmake/packaging.cmake staging it)
#   ALPHAENGINE_DXC_LIBRARY_FILE, ALPHAENGINE_DXC_LIBRARY_NAME,
#   ALPHAENGINE_DXC_VALIDATOR_FILE
#                                global properties: the library's file, the
#                                name it is loaded under and the validator
#                                (Windows, or empty), which alpha_add_game()
#                                copies beside a game's executable

set(ALPHAENGINE_DXC "auto" CACHE STRING "Where DXC comes from: auto, sdk or fetch")
set_property(CACHE ALPHAENGINE_DXC PROPERTY STRINGS auto sdk fetch)

set(ALPHAENGINE_DXC_RELEASE_URL
    "https://github.com/microsoft/DirectXShaderCompiler/releases/download/v1.8.2505.1/linux_dxc_2025_07_14.x86_64.tar.gz")
set(ALPHAENGINE_DXC_RELEASE_SHA256 "f2213da1fc99dc8778c8823078e16ba97c7f80f86a1d4520ab1adf4b462bc48c")

if(WIN32)
    set(alpha_dxc_library_name "dxcompiler.dll")
elseif(APPLE)
    set(alpha_dxc_library_name "libdxcompiler.dylib")
else()
    set(alpha_dxc_library_name "libdxcompiler.so")
endif()

unset(ALPHAENGINE_DXC_INCLUDE_DIR)
unset(ALPHAENGINE_DXC_LIBRARY)

if(NOT ALPHAENGINE_DXC STREQUAL "fetch")
    # The SDK keeps the header beside the Vulkan headers and the library in
    # bin/ (Windows, next to dxc.exe) or lib/.
    set(alpha_dxc_sdk_roots)
    if(DEFINED ENV{VULKAN_SDK})
        list(APPEND alpha_dxc_sdk_roots "$ENV{VULKAN_SDK}")
    endif()
    foreach(include_dir IN LISTS Vulkan_INCLUDE_DIRS)
        get_filename_component(root "${include_dir}" DIRECTORY)
        list(APPEND alpha_dxc_sdk_roots "${root}")
    endforeach()
    find_path(ALPHAENGINE_DXC_SDK_INCLUDE_DIR dxc/dxcapi.h
        HINTS ${Vulkan_INCLUDE_DIRS}
        PATHS ${alpha_dxc_sdk_roots}
        PATH_SUFFIXES include Include
        NO_CACHE)
    find_file(ALPHAENGINE_DXC_SDK_LIBRARY "${alpha_dxc_library_name}"
        PATHS ${alpha_dxc_sdk_roots}
        PATH_SUFFIXES Bin bin lib Lib
        NO_DEFAULT_PATH
        NO_CACHE)
    if(ALPHAENGINE_DXC_SDK_INCLUDE_DIR AND ALPHAENGINE_DXC_SDK_LIBRARY)
        set(ALPHAENGINE_DXC_INCLUDE_DIR "${ALPHAENGINE_DXC_SDK_INCLUDE_DIR}")
        set(ALPHAENGINE_DXC_LIBRARY "${ALPHAENGINE_DXC_SDK_LIBRARY}")
        message(STATUS "DXC: the Vulkan SDK's, ${ALPHAENGINE_DXC_LIBRARY}")
    elseif(ALPHAENGINE_DXC STREQUAL "sdk")
        message(FATAL_ERROR "ALPHAENGINE_DXC=sdk, but the Vulkan SDK has no DXC (dxc/dxcapi.h and "
            "${alpha_dxc_library_name}); install the SDK's DXC or configure with ALPHAENGINE_DXC=auto or fetch")
    endif()
endif()

if(NOT ALPHAENGINE_DXC_LIBRARY)
    if(NOT (CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64|amd64)$"))
        message(FATAL_ERROR "DXC: the Vulkan SDK has no DXC, and the pinned DXC release is a Linux x86-64 build; "
            "install a Vulkan SDK with DXC (the LunarG SDK has it)")
    endif()
    include(FetchContent)
    FetchContent_Declare(
        dxc
        URL "${ALPHAENGINE_DXC_RELEASE_URL}"
        URL_HASH "SHA256=${ALPHAENGINE_DXC_RELEASE_SHA256}"
        DOWNLOAD_EXTRACT_TIMESTAMP TRUE
        SYSTEM
    )
    # The archive holds no CMake project, so this only downloads and
    # unpacks it.
    FetchContent_MakeAvailable(dxc)
    set(ALPHAENGINE_DXC_INCLUDE_DIR "${dxc_SOURCE_DIR}/include")
    set(ALPHAENGINE_DXC_LIBRARY "${dxc_SOURCE_DIR}/lib/${alpha_dxc_library_name}")
    if(NOT EXISTS "${ALPHAENGINE_DXC_INCLUDE_DIR}/dxc/dxcapi.h" OR NOT EXISTS "${ALPHAENGINE_DXC_LIBRARY}")
        message(FATAL_ERROR "DXC: the fetched release at ${dxc_SOURCE_DIR} has no dxc/dxcapi.h or "
            "${alpha_dxc_library_name}")
    endif()
    message(STATUS "DXC: the pinned release, ${ALPHAENGINE_DXC_LIBRARY}")
endif()

# The library's real file (the SDK's may be a chain of symbolic links),
# copied beside the executables under the name the loader asks for.
file(REAL_PATH "${ALPHAENGINE_DXC_LIBRARY}" alpha_dxc_library_file)
# On Windows DXC signs the DXIL it compiles for the Direct3D 12 backend with
# its validator, dxil.dll, which it loads from beside itself; Direct3D 12
# refuses unsigned DXIL. The validator beside the library found is copied
# with it (alpha_dxc_validator_file, empty when there is none).
set(alpha_dxc_validator_file "")
set(alpha_dxc_validator_copy "")
if(WIN32)
    get_filename_component(alpha_dxc_library_dir "${alpha_dxc_library_file}" DIRECTORY)
    if(EXISTS "${alpha_dxc_library_dir}/dxil.dll")
        set(alpha_dxc_validator_file "${alpha_dxc_library_dir}/dxil.dll")
        set(alpha_dxc_validator_copy COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${alpha_dxc_validator_file}" "$<TARGET_FILE_DIR:alpha_shaderc>/dxil.dll")
        message(STATUS "DXC: the validator, ${alpha_dxc_validator_file}")
    else()
        message(WARNING "DXC: no dxil.dll beside ${alpha_dxc_library_file}; the DXIL it compiles is unsigned, "
            "which Direct3D 12 refuses")
    endif()
endif()
# The same files, for alpha_add_game() (cmake/AlphaEngineGame.cmake), which
# copies them beside a game's executable in a tools build.
set_property(GLOBAL PROPERTY ALPHAENGINE_DXC_LIBRARY_FILE "${alpha_dxc_library_file}")
set_property(GLOBAL PROPERTY ALPHAENGINE_DXC_LIBRARY_NAME "${alpha_dxc_library_name}")
set_property(GLOBAL PROPERTY ALPHAENGINE_DXC_VALIDATOR_FILE "${alpha_dxc_validator_file}")
add_custom_target(alpha_dxc_runtime
    COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:alpha_shaderc>"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${alpha_dxc_library_file}" "$<TARGET_FILE_DIR:alpha_shaderc>/${alpha_dxc_library_name}"
    ${alpha_dxc_validator_copy}
    COMMENT "Copying ${alpha_dxc_library_name} beside the executables"
    VERBATIM)

target_include_directories(alpha_rhi SYSTEM PRIVATE "${ALPHAENGINE_DXC_INCLUDE_DIR}")
target_compile_definitions(alpha_rhi PRIVATE
    ALPHAENGINE_DXC_LIBRARY_NAME="${alpha_dxc_library_name}"
    ALPHAENGINE_DXC_LIBRARY_PATH="${alpha_dxc_library_file}")
target_link_libraries(alpha_rhi PRIVATE ${CMAKE_DL_LIBS})
if(WIN32)
    # CoTaskMemFree, for the strings DXC hands back.
    target_link_libraries(alpha_rhi PRIVATE ole32)
endif()
add_dependencies(alpha_rhi alpha_dxc_runtime)
