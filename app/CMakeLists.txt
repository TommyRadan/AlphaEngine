# SPDX-License-Identifier: MIT
# Copyright (c) 2015-2026 Tomislav Radanovic

target_sources(alpha_app PRIVATE
    application.cpp
    application.hpp
    game_settings.cpp
    game_settings.hpp
    include/alpha/alpha.hpp
    include/alpha/ai.hpp
    include/alpha/application.hpp
    include/alpha/assets.hpp
    include/alpha/audio.hpp
    include/alpha/components.hpp
    include/alpha/crowd.hpp
    include/alpha/debug_draw.hpp
    include/alpha/deprecated.hpp
    include/alpha/gameplay.hpp
    include/alpha/input.hpp
    include/alpha/localization.hpp
    include/alpha/log.hpp
    include/alpha/math.hpp
    include/alpha/module.hpp
    include/alpha/networking.hpp
    include/alpha/physics.hpp
    include/alpha/render_passes.hpp
    include/alpha/rendering.hpp
    include/alpha/save.hpp
    include/alpha/scene.hpp
    include/alpha/scripting.hpp
    include/alpha/settings.hpp
    include/alpha/ui.hpp
    linked_module_libraries.cpp
    linked_module_libraries.hpp
    message_box.cpp
    message_box.hpp
    module_libraries.cpp
    module_libraries.hpp
    project.cpp
    project.hpp
    project_modules.cpp
    project_modules.hpp
    project_selection.cpp
    project_selection.hpp
)

# The public API game code includes, as <alpha/...> (see
# include/alpha/alpha.hpp); a game's sources may include nothing else of the
# engine (see alpha_add_game in cmake/AlphaEngineGame.cmake).
target_include_directories(alpha_app PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>)

# <alpha/version.hpp>, the engine's version from the root project(),
# written at configure time into an include directory of its own beside
# the API's headers.
set(alpha_api_generated_root ${CMAKE_CURRENT_BINARY_DIR}/api_generated)
configure_file(${CMAKE_CURRENT_SOURCE_DIR}/version.hpp.in ${alpha_api_generated_root}/alpha/version.hpp @ONLY)
target_include_directories(alpha_app PUBLIC $<BUILD_INTERFACE:${alpha_api_generated_root}>)
# Where it is, for the install rules of the engine's package
# (cmake/install_package.cmake).
set_property(TARGET alpha_app PROPERTY ALPHAENGINE_API_GENERATED_ROOT ${alpha_api_generated_root})

# The engine headers the public API may reach (api_headers.cmake), checked
# against the <alpha/...> headers before alpha_app compiles: the check
# reruns whenever one of the API's headers or the list changes, and fails
# the build on a header the API reaches that the list lacks, or on an
# entry it no longer reaches.
include(${CMAKE_CURRENT_SOURCE_DIR}/api_headers.cmake)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/api_headers.cmake)
get_target_property(alpha_app_sources alpha_app SOURCES)
set(alpha_api_check_inputs "")
foreach(source IN LISTS alpha_app_sources)
    if(source MATCHES "^include/alpha/")
        list(APPEND alpha_api_check_inputs ${CMAKE_CURRENT_SOURCE_DIR}/${source})
    endif()
endforeach()
foreach(header IN LISTS ALPHAENGINE_API_INTERNAL_HEADERS)
    list(APPEND alpha_api_check_inputs ${PROJECT_SOURCE_DIR}/${header})
endforeach()
set(alpha_api_check_stamp ${CMAKE_CURRENT_BINARY_DIR}/api_headers.stamp)
add_custom_command(
    OUTPUT ${alpha_api_check_stamp}
    COMMAND ${CMAKE_COMMAND}
        -DSOURCE_ROOT=${PROJECT_SOURCE_DIR}
        -DAPI_ROOT=${CMAKE_CURRENT_SOURCE_DIR}/include
        -DALLOWLIST=${CMAKE_CURRENT_SOURCE_DIR}/api_headers.cmake
        -DSTAMP=${alpha_api_check_stamp}
        -P ${PROJECT_SOURCE_DIR}/cmake/check_api_headers.cmake
    DEPENDS ${alpha_api_check_inputs} ${CMAKE_CURRENT_SOURCE_DIR}/api_headers.cmake
        ${PROJECT_SOURCE_DIR}/cmake/check_api_headers.cmake
    COMMENT "Checking the public API's headers against the engine headers it may include"
    VERBATIM)
add_custom_target(alpha_api_header_check DEPENDS ${alpha_api_check_stamp})
add_dependencies(alpha_app alpha_api_header_check)

# alpha_api, the public API as game code compiles against it: the
# <alpha/...> headers, and an include directory that holds, for each
# engine header of api_headers.cmake, a forwarding header at the same path
# that includes the engine's own by its absolute path. An engine header
# the API includes, and the ones it includes in turn, resolve through the
# forwarding headers; any other engine header is not on the include path,
# so game code that includes one fails to compile. The forwarding headers
# are written at configure time, each only when its content changes, and
# one whose header left the list is removed. alpha_api links alpha_app,
# whose usage requirements (the third-party headers the engine's public
# headers include, ALPHAENGINE_TOOLS) game code needs as well, or with
# ALPHAENGINE_SHARED the shared engine, which carries the same usage
# requirements (see cmake/shared_engine.cmake).
set(alpha_api_forwarding_root ${CMAKE_CURRENT_BINARY_DIR}/api_include)
foreach(header IN LISTS ALPHAENGINE_API_INTERNAL_HEADERS)
    set(alpha_api_forwarded ${PROJECT_SOURCE_DIR}/${header})
    string(CONCAT alpha_api_forwarding_content
        "// Generated by the engine's build (app/CMakeLists.txt): <@header@> is part of the public API.\n"
        "#include \"@alpha_api_forwarded@\"\n")
    file(CONFIGURE OUTPUT ${alpha_api_forwarding_root}/${header} CONTENT "${alpha_api_forwarding_content}" @ONLY)
endforeach()
file(GLOB_RECURSE alpha_api_forwarding_headers RELATIVE ${alpha_api_forwarding_root} ${alpha_api_forwarding_root}/*)
foreach(header IN LISTS alpha_api_forwarding_headers)
    if(NOT header IN_LIST ALPHAENGINE_API_INTERNAL_HEADERS)
        file(REMOVE ${alpha_api_forwarding_root}/${header})
    endif()
endforeach()
add_library(alpha_api INTERFACE)
target_include_directories(alpha_api INTERFACE
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<BUILD_INTERFACE:${alpha_api_forwarding_root}>)
if(ALPHAENGINE_SHARED)
    target_link_libraries(alpha_api INTERFACE alpha_engine_shared)
else()
    target_link_libraries(alpha_api INTERFACE alpha_app)
endif()

# alpha_tools_api, the engine as a tool compiles against it, which a tool
# links as AlphaEngine::tools (the root CMakeLists.txt): the public API and
# every engine header, by its path from the source root. A tool — the
# editor, AlphaEditor (github.com/TommyRadan/AlphaEditor) — plugs into the
# engine's extension points for tools (runtime/tool.hpp) and reads and edits
# the engine's internals (the renderer and its views, the type registry,
# the serializer, the GPU device), which the public API keeps from game
# code; so the tools API is a set of its own, and game code, which links
# alpha_api, never sees it. It links the engine as games do, the static
# modules or, with ALPHAENGINE_SHARED, the shared engine, so a tool's
# executable holds one engine, and the build settings AlphaEngine::Engine
# carries (C++20, libc++ under Clang, the sanitizers), so a target that
# links it alone (a tool's unit tests) compiles and links as the engine
# does; such a target registers no table of precompiled shader variants
# and compiles shaders at run time
# (rendering_engine/gpu/precompiled_shaders.hpp). The shared engine
# exports what ALPHA_API marks, in the headers the public API reaches and
# in those of the engine's internals a tool calls (see
# cmake/shared_engine.cmake).
add_library(alpha_tools_api INTERFACE)
target_include_directories(alpha_tools_api INTERFACE ${PROJECT_SOURCE_DIR} ${CMAKE_CURRENT_SOURCE_DIR}/include)
if(ALPHAENGINE_SHARED)
    target_link_libraries(alpha_tools_api INTERFACE alpha_engine_shared alpha_build_settings)
else()
    target_link_libraries(alpha_tools_api INTERFACE alpha_app alpha_build_settings)
endif()

# The game's runner: the entry point alpha_add_game() gives a game's
# executable (see cmake/AlphaEngineGame.cmake). It includes
# <alpha/application.hpp> alone and calls the game's app::register_modules,
# and registers no tool: a tool's executable has a main() of its own that
# does (alpha_add_game(... NO_MAIN)).
target_sources(alpha_runner PRIVATE
    runner/main.cpp
)
