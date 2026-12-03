# SPDX-License-Identifier: MIT
# Copyright (c) 2015-2026 Tomislav Radanovic

# The version file of an engine source tree's AlphaEngineConfig.cmake:
# the version the root CMakeLists.txt's project() states, compatible with
# a request for it or an older version, as alpha_require_engine_version()
# and an installed package's version file are.

get_filename_component(alpha_engine_source_root "${CMAKE_CURRENT_LIST_DIR}" DIRECTORY)
file(STRINGS "${alpha_engine_source_root}/CMakeLists.txt" alpha_engine_project
    REGEX "^project\\(AlphaEngine VERSION [0-9]+\\.[0-9]+\\.[0-9]+")
if(NOT alpha_engine_project MATCHES "VERSION ([0-9]+\\.[0-9]+\\.[0-9]+)")
    set(PACKAGE_VERSION_UNSUITABLE TRUE)
    return()
endif()
set(PACKAGE_VERSION "${CMAKE_MATCH_1}")
if(PACKAGE_FIND_VERSION AND PACKAGE_VERSION VERSION_LESS PACKAGE_FIND_VERSION)
    set(PACKAGE_VERSION_COMPATIBLE FALSE)
else()
    set(PACKAGE_VERSION_COMPATIBLE TRUE)
    if(PACKAGE_FIND_VERSION AND PACKAGE_VERSION VERSION_EQUAL PACKAGE_FIND_VERSION)
        set(PACKAGE_VERSION_EXACT TRUE)
    endif()
endif()
