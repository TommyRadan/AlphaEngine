# SPDX-License-Identifier: MIT
# Copyright (c) 2015-2026 Tomislav Radanovic

target_sources(alpha_app PRIVATE
    application.cpp
    application.hpp
    include/alpha/alpha.hpp
    include/alpha/application.hpp
    include/alpha/assets.hpp
    include/alpha/audio.hpp
    include/alpha/components.hpp
    include/alpha/debug_draw.hpp
    include/alpha/input.hpp
    include/alpha/log.hpp
    include/alpha/math.hpp
    include/alpha/module.hpp
    include/alpha/physics.hpp
    include/alpha/render_passes.hpp
    include/alpha/rendering.hpp
    include/alpha/scene.hpp
    include/alpha/scripting.hpp
    include/alpha/ui.hpp
    project.cpp
    project.hpp
)

# The public API game code includes, as <alpha/...> (see
# include/alpha/alpha.hpp); the stock executable's game modules may include
# nothing else of the engine (see the root CMakeLists.txt).
target_include_directories(alpha_app PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)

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

# The entry points: the game's (AlphaEngine) and the standalone editor's
# (AlphaEditor), each linked with the game modules (alpha_game, see
# external/). Each includes <alpha/application.hpp> alone.
if(ALPHAENGINE_BUILD_SAMPLES)
    target_sources(AlphaEngine PRIVATE
        main.cpp
    )
    target_sources(AlphaEditor PRIVATE
        editor_main.cpp
    )
endif()
