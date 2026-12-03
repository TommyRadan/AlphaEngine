# SPDX-License-Identifier: MIT
# Copyright (c) 2015-2026 Tomislav Radanovic

# A minimal game built against the engine as a subproject, the way a game
# repository with AlphaEngine as a git submodule builds: it adds the
# engine with add_subdirectory() and links AlphaEngine::Engine. CI
# configures, builds and runs it on every platform (the consumer job in
# .github/workflows/ci.yml), which shows that the engine builds inside
# another project and leaves the game's own build settings alone:
#
#   cmake -S tests/consumer -B build-consumer -G Ninja -DCMAKE_BUILD_TYPE=Release
#   cmake --build build-consumer
#   build-consumer/bin/alpha_consumer --help
#
# ALPHAENGINE_ROOT names the engine's source tree, the repository root
# this directory is in by default.

cmake_minimum_required(VERSION 3.25)
project(alpha_consumer CXX)

set(ALPHAENGINE_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../.." CACHE PATH "The engine's source tree")

# The game's own output directory and configurations, which the engine
# must leave as they are.
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
set(consumer_build_type "${CMAKE_BUILD_TYPE}")
set(consumer_configuration_types "${CMAKE_CONFIGURATION_TYPES}")

add_subdirectory("${ALPHAENGINE_ROOT}" alpha)

if(NOT "${CMAKE_BUILD_TYPE}" STREQUAL "${consumer_build_type}")
    message(FATAL_ERROR "The engine changed the game's build type from '${consumer_build_type}' "
        "to '${CMAKE_BUILD_TYPE}'")
endif()
if(NOT "${CMAKE_CONFIGURATION_TYPES}" STREQUAL "${consumer_configuration_types}")
    message(FATAL_ERROR "The engine changed the game's configurations from '${consumer_configuration_types}' "
        "to '${CMAKE_CONFIGURATION_TYPES}'")
endif()
# The contract's targets are there, and what the engine builds only at the
# top level is not.
foreach(target IN ITEMS AlphaEngine::Engine AlphaEngine::cook AlphaEngine::shaderc)
    if(NOT TARGET ${target})
        message(FATAL_ERROR "The engine defines no ${target}")
    endif()
endforeach()
# The engine's built-in content, which a game installs beside its executable.
get_target_property(consumer_engine_content AlphaEngine::Engine ALPHAENGINE_ENGINE_CONTENT_DIR)
if(NOT IS_DIRECTORY "${consumer_engine_content}")
    message(FATAL_ERROR "AlphaEngine::Engine names no engine content directory (got '${consumer_engine_content}')")
endif()
foreach(target IN ITEMS AlphaEngine AlphaEditor alpha_game alpha_tests)
    if(TARGET ${target})
        message(FATAL_ERROR "The engine defines ${target} as a subproject")
    endif()
endforeach()

add_executable(alpha_consumer main.cpp)
target_link_libraries(alpha_consumer PRIVATE AlphaEngine::Engine)
