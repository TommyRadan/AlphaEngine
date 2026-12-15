# SPDX-License-Identifier: MIT
# Copyright (c) 2015-2026 Tomislav Radanovic

# The unit tests: one file per area, under the directory of the module it
# tests, plus the runner's entry point and the helpers the tests share
# (support/). Every file builds into the one alpha_tests executable (see
# the root CMakeLists.txt), which links the engine libraries and doctest.
target_sources(alpha_tests PRIVATE
    main.cpp
    support/material_fixture.cpp
    support/material_fixture.hpp
    support/test_support.cpp
    support/test_support.hpp
    support/type_key_probe.cpp
    module/linked_module_library.cpp
)

# Each module's tests are listed in its directory's CMakeLists.txt.
add_subdirectory(app)
add_subdirectory(assets)
add_subdirectory(core)
add_subdirectory(platform)
add_subdirectory(rendering_engine)
add_subdirectory(runtime)

# The game module library the loader tests find linked into the executable,
# compiled as alpha_add_game_module() compiles one with the static engine
# (cmake/AlphaEngineGame.cmake): its entry point named by
# ALPHA_GAME_MODULE_LIBRARY_ENTRY.
set_source_files_properties(module/linked_module_library.cpp TARGET_DIRECTORY alpha_tests PROPERTIES
    COMPILE_DEFINITIONS ALPHA_GAME_MODULE_LIBRARY_ENTRY=alpha_module_entry_test_linked)

# The repository root, where a test finds the projects and test data under tests/.
target_compile_definitions(alpha_tests PRIVATE ALPHAENGINE_SOURCE_DIR="${PROJECT_SOURCE_DIR}")
target_compile_definitions(alpha_tests PRIVATE DOCTEST_CONFIG_USE_STD_HEADERS)
if(MSVC)
    target_compile_options(alpha_tests PRIVATE /utf-8)
endif()

# The web build's tests run under Node (node Binaries/alpha_tests.js), on the
# build machine's file system, where they find the engine's test data and
# write their temporary directories.
if(EMSCRIPTEN)
    target_link_options(alpha_tests PRIVATE
        -sENVIRONMENT=node
        -sNODERAWFS=1
        -sALLOW_MEMORY_GROWTH=1
        -sSTACK_SIZE=8388608
        -sEXIT_RUNTIME=1)
    # Threaded, main() runs on a worker of its own, so Node's main thread is
    # free to start the threads a test makes beyond the pool.
    if(ALPHAENGINE_WEB_THREADS)
        target_link_options(alpha_tests PRIVATE -sPROXY_TO_PTHREAD=1)
    endif()
endif()

# The test modules (tests/module/): shared libraries that tests load
# through platform::dynamic_library. alpha_test_module checks that a module
# library and the engine share one instance of the engine's state
# (runtime/module_state_tests.cpp); alpha_test_module_library, a game
# module library with its entry point, alpha_test_module_mismatched, one
# built against another engine version, and alpha_test_module_no_entry, a
# shared library without the entry point, are what the module library
# loader is tested on (app/module_libraries_tests.cpp), and
# alpha_test_module_reload_<1..5>, five builds of one game module
# library, what it reloads. Each is compiled without GNU unique symbols, as
# a game module library is, so a library a test closes is unmapped and
# runs its static initialisers again when the next test opens it; the
# tests that keep state of one in the engine still load a library no
# other test loads. Each is compiled as
# game code is, against the engine's headers with the engine's usage
# requirements, and links no engine library: its references to the engine
# resolve, as it loads, to the engine in alpha_tests, which exports its
# symbols (ENABLE_EXPORTS; in the shared form, what ALPHA_API marks, since
# the engine's code is compiled with hidden visibility there). Built
# outside Windows, where an executable lends its symbols to a library it
# loads; the module libraries a game loads link the shared engine instead.
# The web build loads no library at run time.
if(NOT WIN32 AND NOT EMSCRIPTEN)
    # On macOS a module's references resolve at load time, and ld64's
    # link-time optimisation drops a global of alpha_tests that alpha_tests
    # does not use itself unless told the executable exports its symbols
    # (ELF linkers keep them for -rdynamic).
    if(APPLE)
        target_link_options(alpha_tests PRIVATE -Wl,-export_dynamic)
    endif()
    # Adds the test module <target> from the given sources, built with
    # alpha_tests, which finds it by its path in the build tree, named by
    # the compile definition <definition>.
    function(alpha_add_test_module target definition)
        add_library(${target} MODULE)
        target_sources(${target} PRIVATE ${ARGN})
        target_compile_features(${target} PRIVATE cxx_std_20)
        target_include_directories(${target} PRIVATE
            "${PROJECT_SOURCE_DIR}"
            $<TARGET_PROPERTY:alpha_app,INTERFACE_INCLUDE_DIRECTORIES>)
        target_include_directories(${target} SYSTEM PRIVATE
            $<TARGET_PROPERTY:alpha_app,INTERFACE_SYSTEM_INCLUDE_DIRECTORIES>)
        target_compile_definitions(${target} PRIVATE
            $<TARGET_PROPERTY:alpha_app,INTERFACE_COMPILE_DEFINITIONS>)
        target_compile_options(${target} PRIVATE
            $<TARGET_PROPERTY:alpha_app,INTERFACE_COMPILE_OPTIONS>)
        alpha_target_settings(${target})
        if(APPLE)
            target_link_options(${target} PRIVATE -undefined dynamic_lookup)
        endif()
        # As a game module library is (alpha_add_game_module): a library a
        # test closes is unmapped, and opened again it starts afresh.
        if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
            target_compile_options(${target} PRIVATE -fno-gnu-unique)
        endif()
        set_target_properties(${target} PROPERTIES EXCLUDE_FROM_ALL ON)
        add_dependencies(alpha_tests ${target})
        target_compile_definitions(alpha_tests PRIVATE ${definition}="$<TARGET_FILE:${target}>")
    endfunction()
    alpha_add_test_module(alpha_test_module ALPHA_TEST_MODULE_PATH
        module/test_module.cpp
        module/test_module.hpp)
    alpha_add_test_module(alpha_test_module_library ALPHA_TEST_MODULE_LIBRARY_PATH
        module/module_library.cpp)
    alpha_add_test_module(alpha_test_module_mismatched ALPHA_TEST_MODULE_MISMATCHED_PATH
        module/mismatched_library.cpp)
    alpha_add_test_module(alpha_test_module_no_entry ALPHA_TEST_MODULE_NO_ENTRY_PATH
        module/no_entry_library.cpp)
    foreach(build IN ITEMS 1 2 3 4 5 6 7)
        alpha_add_test_module(alpha_test_module_reload_${build} ALPHA_TEST_MODULE_RELOAD_${build}_PATH
            module/reload_library.cpp)
        target_compile_definitions(alpha_test_module_reload_${build} PRIVATE RELOAD_BUILD=${build})
    endforeach()
endif()
