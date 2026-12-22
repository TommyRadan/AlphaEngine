# SPDX-License-Identifier: MIT
# Copyright (c) 2015-2026 Tomislav Radanovic

# The native consumer game's module as a game module library,
# ConsumerGameplay (alpha_add_game_module()), built from the native game's
# module (../native_game/src/module.cpp) and the library's entry point
# (../native_game/src/library.cpp), run by alpha_consumer_runner, a
# runner with no sources of its own that names the library in
# MODULE_LIBRARIES and whose project names it in its module_libraries:
# with the shared engine the application loads the library from beside
# the runner, with the static engine the library is linked into the
# runner, and the same CMakeLists.txt and project.json build and run
# both. The project runs the native game's content and module, with the
# consumer greeter plugin's module and the module of its game module
# library. Its Release build runs on the native game's shader variants
# (VARIANTS). Like the native game, it uses none of the engine's optional
# features. Packaged (alpha_package_game()) with the module libraries
# beside the runner with the shared engine, linked into it with the
# static engine.
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/module_game")
alpha_add_game_module(ConsumerGameplay
    SOURCES ../native_game/src/library.cpp ../native_game/src/module.cpp
    FEATURES)
alpha_add_game(alpha_consumer_runner
    PROJECT project.json
    VARIANTS ../native_game/variants.json
    FEATURES
    PLUGINS consumer_greeter
    MODULE_LIBRARIES ConsumerGameplay
    MIN_VERSION 0.1)
alpha_package_game(alpha_consumer_runner)

# With the shared engine, a second build of the same library, whose
# turning behaviour turns twice as fast and says so as it is enabled,
# written to next/ where the runner does not look: CI's consumer job copies
# it over ConsumerGameplay while the runner of a tools build runs, which
# reloads it, as a rebuild would. A library linked into the executable is
# never reloaded.
if(TARGET AlphaEngine::engine_shared)
    alpha_add_game_module(ConsumerGameplayNext
        SOURCES ../native_game/src/library.cpp ../native_game/src/module.cpp
        FEATURES)
    target_compile_definitions(ConsumerGameplayNext PRIVATE CONSUMER_TURN_SPEED=2)
    set_target_properties(ConsumerGameplayNext PROPERTIES
        OUTPUT_NAME ConsumerGameplay
        LIBRARY_OUTPUT_DIRECTORY "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/next"
        # MSVC's import library, which would be the first library's file otherwise.
        ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/next")
    add_dependencies(alpha_consumer_runner ConsumerGameplayNext)
endif()
