# SPDX-License-Identifier: MIT
# Copyright (c) 2015-2026 Tomislav Radanovic

# The settings the engine needs from the top-level project that only take
# effect before its project() call. The engine's root CMakeLists.txt
# includes this file when the engine is the top-level project, and a game
# includes it before its own project(), from the engine's source tree (a
# git submodule, say) or from an installed package:
#
#   cmake_minimum_required(VERSION 3.25)
#   include(alpha/cmake/AlphaEnginePreProject.cmake)
#   project(MyGame CXX)
#   add_subdirectory(alpha)
#
#   include(<package>/lib/cmake/AlphaEngine/AlphaEnginePreProject.cmake)
#   project(MyGame CXX)
#   find_package(AlphaEngine 0.1 REQUIRED)
#
# It sets:
#
# - the Development configuration among a multi-config generator's
#   configurations (Visual Studio, Ninja Multi-Config): CMake's own four
#   and Development when the project names none, or Development added to
#   the list it names. The flags of the configuration are the engine's
#   (cmake/development_configuration.cmake); a single-config generator
#   builds it with CMAKE_BUILD_TYPE=Development, which needs nothing here;
# - the oldest macOS the build runs on, CMAKE_OSX_DEPLOYMENT_TARGET 13.3,
#   the first whose C++ library has the floating-point std::to_chars the
#   engine uses, which also covers the Metal backend (macOS 13), unless
#   the project names one.
#
# A value the project or the command line gives first is kept.

include_guard(GLOBAL)

if(DEFINED PROJECT_NAME)
    message(FATAL_ERROR "AlphaEnginePreProject.cmake belongs before the top-level project() call, and "
        "project(${PROJECT_NAME}) has run already")
endif()

get_property(alpha_pre_project_multi_config GLOBAL PROPERTY GENERATOR_IS_MULTI_CONFIG)
if(alpha_pre_project_multi_config)
    if(NOT DEFINED CMAKE_CONFIGURATION_TYPES)
        set(CMAKE_CONFIGURATION_TYPES "Debug;Release;RelWithDebInfo;MinSizeRel;Development" CACHE STRING
            "The configurations a multi-config generator builds")
    elseif(NOT "Development" IN_LIST CMAKE_CONFIGURATION_TYPES)
        set(alpha_pre_project_configurations ${CMAKE_CONFIGURATION_TYPES} Development)
        set(CMAKE_CONFIGURATION_TYPES "${alpha_pre_project_configurations}" CACHE STRING
            "The configurations a multi-config generator builds" FORCE)
        unset(alpha_pre_project_configurations)
    endif()
endif()
unset(alpha_pre_project_multi_config)

if(CMAKE_HOST_SYSTEM_NAME STREQUAL "Darwin" AND NOT DEFINED CMAKE_OSX_DEPLOYMENT_TARGET)
    set(CMAKE_OSX_DEPLOYMENT_TARGET "13.3" CACHE STRING "The oldest macOS the build runs on")
endif()
