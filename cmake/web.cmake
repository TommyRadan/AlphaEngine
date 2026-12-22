# SPDX-License-Identifier: MIT
# Copyright (c) 2015-2026 Tomislav Radanovic

# The web build: the engine and its games compiled to WebAssembly with
# Emscripten (the `web` and `web-release` presets), run in a browser page,
# or under Node for the unit tests. Included by the root CMakeLists.txt
# when the toolchain is Emscripten's, before the third-party libraries.
#
#   - The engine is static: ALPHAENGINE_SHARED fails the configure, and a
#     game links its module libraries in (app/linked_module_libraries.hpp).
#   - Networking, Vulkan, Direct3D 12, Metal and the tools are off
#     (cmake/features.cmake), so every configuration runs on the shader
#     table alpha_shaderc precompiles, and no Vulkan SDK or DXC is needed.
#   - Every C++ target, first-party and third-party, is compiled and linked
#     with WebAssembly exceptions (-fwasm-exceptions); alpha_core carries
#     them, and a threaded build's -pthread, to a game's targets.
#   - The build's host tools, alpha_cook and alpha_shaderc, run on the
#     build machine: from ALPHAENGINE_HOST_TOOLS, a directory holding them
#     (a native build's Binaries/, or an installed sdk package's bin/), else
#     built from the engine's sources by a native build of their own, run as
#     an external project with the host's compilers. With the WebGPU backend
#     (on by default, the browser's WebGPU, cmake/webgpu.cmake) the shader
#     table is WGSL, which only an alpha_shaderc built with the WebGPU backend
#     (ALPHAENGINE_WITH_WEBGPU, native Dawn) writes: the external project
#     builds one so, and a directory ALPHAENGINE_HOST_TOOLS names must hold
#     one.
#   - With ALPHAENGINE_WEB_THREADS (on by default) the engine and every
#     library are compiled with WebAssembly threads (-pthread), and the
#     engine's threads, the job pool's workers and the I/O thread, run on web
#     workers the page makes as it loads (ALPHAENGINE_WEB_THREAD_POOL of
#     them, the most the engine starts, cmake/features.cmake): a worker made
#     later would start only once the browser's main thread, which waits on
#     the jobs it hands out, yields. Shared memory needs a cross-origin-
#     isolated page, served with Cross-Origin-Opener-Policy: same-origin and
#     Cross-Origin-Embedder-Policy: require-corp
#     (scripts/run_web_game.mjs --isolated).
#   - Without it the engine starts no thread of its own (ALPHA_WITH_THREADS
#     is 0): the job pool runs every job inline and the I/O requests are
#     served between frames, so a page needs no cross-origin isolation.

if(ALPHAENGINE_SHARED)
    message(FATAL_ERROR "ALPHAENGINE_SHARED: the web build links the engine statically")
endif()

# What every object and every executable of a web build has to be made with
# alike. The directory's options reach the engine's targets and the libraries
# it fetches; the root CMakeLists.txt puts them on alpha_core as well, for the
# targets of a game that adds the engine, which are outside the directory.
set(alpha_web_compile_options -fwasm-exceptions)
set(alpha_web_link_options -fwasm-exceptions)
if(ALPHAENGINE_WEB_THREADS)
    list(APPEND alpha_web_compile_options -pthread)
    list(APPEND alpha_web_link_options -pthread "-sPTHREAD_POOL_SIZE=${ALPHAENGINE_WEB_THREAD_POOL}")
endif()
add_compile_options(${alpha_web_compile_options})
add_link_options(${alpha_web_link_options})
if(ALPHAENGINE_WEB_THREADS)
    message(STATUS "Web build: WebAssembly threads, ${ALPHAENGINE_WEB_THREAD_POOL} web workers")
else()
    message(STATUS "Web build: single-threaded")
endif()

# A threaded build's web package (alpha_package_game(), cmake/package_web.cmake)
# carries the single-threaded build of the same game too when this names the
# build tree of one (the same project, configured with
# ALPHAENGINE_WEB_THREADS=OFF and built first): its page then loads the
# threaded build where the host sends the cross-origin-isolation headers and
# the single-threaded one where it does not.
set(ALPHAENGINE_WEB_SINGLE_THREADED_BUILD "" CACHE PATH
    "The build tree of the single-threaded build a threaded web package carries beside its own; empty for none")

set(ALPHAENGINE_HOST_TOOLS "" CACHE PATH
    "A directory holding alpha_cook and alpha_shaderc built for the build machine; empty builds them")
set(ALPHAENGINE_HOST_C_COMPILER "cc" CACHE STRING "The C compiler of the host tools' build")
set(ALPHAENGINE_HOST_CXX_COMPILER "c++" CACHE STRING "The C++ compiler of the host tools' build")

if(ALPHAENGINE_HOST_TOOLS)
    cmake_path(ABSOLUTE_PATH ALPHAENGINE_HOST_TOOLS NORMALIZE OUTPUT_VARIABLE alpha_host_tools_dir)
    foreach(tool IN ITEMS alpha_cook alpha_shaderc)
        if(NOT EXISTS "${alpha_host_tools_dir}/${tool}${CMAKE_HOST_EXECUTABLE_SUFFIX}")
            message(FATAL_ERROR "ALPHAENGINE_HOST_TOOLS: no ${tool} in ${alpha_host_tools_dir}")
        endif()
    endforeach()
    message(STATUS "Web build: the host tools from ${alpha_host_tools_dir}")
else()
    # The engine's own sources, built natively for the two tools alone, with
    # the build machine's compilers in place of Emscripten's.
    include(ExternalProject)
    set(alpha_host_build_dir "${CMAKE_BINARY_DIR}/host_tools")
    set(alpha_host_tools_dir "${alpha_host_build_dir}/bin")
    ExternalProject_Add(alpha_host_tools_build
        SOURCE_DIR "${PROJECT_SOURCE_DIR}"
        BINARY_DIR "${alpha_host_build_dir}"
        CMAKE_GENERATOR "${CMAKE_GENERATOR}"
        CMAKE_ARGS
            -DCMAKE_TOOLCHAIN_FILE=
            -DCMAKE_BUILD_TYPE=Release
            -DCMAKE_C_COMPILER=${ALPHAENGINE_HOST_C_COMPILER}
            -DCMAKE_CXX_COMPILER=${ALPHAENGINE_HOST_CXX_COMPILER}
            -DALPHAENGINE_BINARIES_DIR=${alpha_host_tools_dir}
            -DALPHAENGINE_BUILD_TESTS=OFF
            -DALPHAENGINE_LTO=OFF
            -DALPHAENGINE_INSTALL_PACKAGE=OFF
            -DALPHAENGINE_WITH_TOOLS=OFF
            -DALPHAENGINE_WITH_NETWORKING=OFF
            # The table's WGSL, for the WebGPU backend, is Tint's, on native Dawn.
            -DALPHAENGINE_WITH_WEBGPU=${ALPHAENGINE_WITH_WEBGPU}
            -DALPHAENGINE_PROFILER=off
        BUILD_COMMAND ${CMAKE_COMMAND} --build <BINARY_DIR> --target alpha_cook alpha_shaderc
        INSTALL_COMMAND ""
        BUILD_ALWAYS ON
        BUILD_BYPRODUCTS
            "${alpha_host_tools_dir}/alpha_cook${CMAKE_HOST_EXECUTABLE_SUFFIX}"
            "${alpha_host_tools_dir}/alpha_shaderc${CMAKE_HOST_EXECUTABLE_SUFFIX}"
        USES_TERMINAL_BUILD ON)
    message(STATUS "Web build: the host tools are built natively in ${alpha_host_build_dir}")
endif()

# The tools by the names the rest of the build gives them (the root
# CMakeLists.txt's AlphaEngine::cook and AlphaEngine::shaderc, alpha_add_game()).
foreach(tool IN ITEMS alpha_cook alpha_shaderc)
    add_executable(${tool} IMPORTED GLOBAL)
    set_target_properties(${tool} PROPERTIES
        IMPORTED_LOCATION "${alpha_host_tools_dir}/${tool}${CMAKE_HOST_EXECUTABLE_SUFFIX}")
    if(TARGET alpha_host_tools_build)
        # Followed by whatever depends on the imported tool in its place.
        add_dependencies(${tool} alpha_host_tools_build)
    endif()
endforeach()

# The page a game's executable is written into (<game>.html): its canvas, its
# console output, and the command line it hands the engine, taken from the
# page's URL query (?--frames=60&--backend=null).
# A game names a page of its own by setting ALPHAENGINE_WEB_SHELL before
# alpha_add_game(), which reads it in the game's directory.
set(ALPHAENGINE_WEB_SHELL "${CMAKE_CURRENT_LIST_DIR}/web/shell.html" CACHE INTERNAL
    "The page alpha_add_game() writes a web game into")
set(ALPHAENGINE_WEB_PRE_JS "${CMAKE_CURRENT_LIST_DIR}/web/arguments.js" CACHE INTERNAL
    "The script that hands a web game the command line from its page's URL query")
set(ALPHAENGINE_WEB_PREFERENCES_JS "${CMAKE_CURRENT_LIST_DIR}/web/preferences.js" CACHE INTERNAL
    "The script that keeps a web game's preference directory in IndexedDB")
# The script that fetches what a web game's engine reads at once from its
# content archive before main runs (platform/web_content.hpp).
set(ALPHAENGINE_WEB_CONTENT_JS "${CMAKE_CURRENT_LIST_DIR}/web/content.js" CACHE INTERNAL
    "The script that fetches a web game's content before it starts")
