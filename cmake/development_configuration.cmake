# SPDX-License-Identifier: MIT
# Copyright (c) 2015-2026 Tomislav Radanovic

# The Development configuration's flags: RelWithDebInfo's compiler and
# linker flags with the NDEBUG definition taken out, so assert() and the
# asserts of the fetched libraries that key on NDEBUG stay on. project()
# leaves an empty cache entry for the flags of a configuration CMake does
# not know, so an empty entry is filled here; one given a value is kept.
# An imported target resolves Development to its own Development variant,
# else its RelWithDebInfo, then its Release one: the map takes the place
# of the configuration's own name in the lookup, so it names Development
# first.
#
# The root CMakeLists.txt includes this file, and so does the installed
# package's AlphaEngineConfig.cmake, so a game builds Development with the
# same flags whether it adds the engine's sources or finds a package.

foreach(lang IN ITEMS C CXX)
    if("${CMAKE_${lang}_FLAGS_DEVELOPMENT}" STREQUAL "")
        string(REGEX REPLACE "[-/]D *NDEBUG" "" flags "${CMAKE_${lang}_FLAGS_RELWITHDEBINFO}")
        string(REGEX REPLACE "  +" " " flags "${flags}")
        string(STRIP "${flags}" flags)
        set(CMAKE_${lang}_FLAGS_DEVELOPMENT "${flags}" CACHE STRING
            "Flags the ${lang} compiler uses in the Development configuration" FORCE)
    endif()
endforeach()
foreach(kind IN ITEMS EXE SHARED MODULE STATIC)
    if("${CMAKE_${kind}_LINKER_FLAGS_DEVELOPMENT}" STREQUAL "")
        set(CMAKE_${kind}_LINKER_FLAGS_DEVELOPMENT "${CMAKE_${kind}_LINKER_FLAGS_RELWITHDEBINFO}" CACHE STRING
            "Linker flags of the Development configuration" FORCE)
    endif()
endforeach()
mark_as_advanced(CMAKE_C_FLAGS_DEVELOPMENT CMAKE_CXX_FLAGS_DEVELOPMENT CMAKE_EXE_LINKER_FLAGS_DEVELOPMENT
    CMAKE_SHARED_LINKER_FLAGS_DEVELOPMENT CMAKE_MODULE_LINKER_FLAGS_DEVELOPMENT CMAKE_STATIC_LINKER_FLAGS_DEVELOPMENT)
set(CMAKE_MAP_IMPORTED_CONFIG_DEVELOPMENT Development RelWithDebInfo Release "")
