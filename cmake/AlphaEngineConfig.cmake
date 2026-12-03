# SPDX-License-Identifier: MIT
# Copyright (c) 2015-2026 Tomislav Radanovic

# AlphaEngineConfig.cmake of an engine source tree: find_package(AlphaEngine)
# loads it when it searches the source tree (its cmake/ directory is one
# of the places find_package looks in below a prefix it is given), and it
# adds the engine to the game's build from source, as
# add_subdirectory(<engine>) does. A game names the source tree the way
# Zephyr's applications name ZEPHYR_BASE, by the ALPHAENGINE_BASE
# environment variable or cache entry, or names its submodule:
#
#   find_package(AlphaEngine 0.1 REQUIRED HINTS $ENV{ALPHAENGINE_BASE} ${ALPHAENGINE_BASE})
#   find_package(AlphaEngine 0.1 REQUIRED HINTS ${CMAKE_CURRENT_SOURCE_DIR}/alpha)
#
# The same call finds an installed package (cmake/install_package.cmake)
# on CMAKE_PREFIX_PATH when neither hint is set, and gives the same
# targets and alpha_add_game() either way. The version file beside this
# one reads the engine's version from the root CMakeLists.txt.

get_filename_component(alpha_engine_source_root "${CMAKE_CURRENT_LIST_DIR}" DIRECTORY)

# The engine is added once per build, into a binary directory of its own;
# a second find_package() finds what the first added.
if(NOT TARGET AlphaEngine::Engine)
    add_subdirectory("${alpha_engine_source_root}" "${CMAKE_BINARY_DIR}/AlphaEngine")
endif()
