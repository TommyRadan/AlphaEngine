# SPDX-License-Identifier: MIT
# Copyright (c) 2015-2026 Tomislav Radanovic

# The native consumer game's module as a game module library, with the
# shared engine only (alpha_add_game_module() needs it): ConsumerGameplay,
# built from the native game's module (../native_game/src/module.cpp) and
# the library's entry point (../native_game/src/library.cpp), beside
# alpha_consumer_runner, a runner with no game code of its own (no
# SOURCES), whose project names the library in its module_libraries and
# runs the native game's content and module from it, with the consumer
# greeter plugin's module and the module of its game module library. Its Release build
# runs on the native game's shader variants (VARIANTS). Like the native game,
# it uses none of the engine's optional features.
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/module_game")
alpha_add_game_module(ConsumerGameplay
    SOURCES ../native_game/src/library.cpp ../native_game/src/module.cpp
    FEATURES)
alpha_add_game(alpha_consumer_runner
    PROJECT project.json
    VARIANTS ../native_game/variants.json
    FEATURES
    PLUGINS consumer_greeter
    MIN_VERSION 0.1)
add_dependencies(alpha_consumer_runner ConsumerGameplay)

# A second build of the same library, whose turning behaviour turns twice
# as fast and says so as it is enabled, written to next/ where the runner
# does not look: CI's consumer job copies it over ConsumerGameplay while the
# runner of a tools build runs, which reloads it, as a rebuild would.
alpha_add_game_module(ConsumerGameplayNext
    SOURCES ../native_game/src/library.cpp ../native_game/src/module.cpp
    FEATURES)
target_compile_definitions(ConsumerGameplayNext PRIVATE CONSUMER_TURN_SPEED=2)
set_target_properties(ConsumerGameplayNext PROPERTIES
    OUTPUT_NAME ConsumerGameplay
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/next")
add_dependencies(alpha_consumer_runner ConsumerGameplayNext)
