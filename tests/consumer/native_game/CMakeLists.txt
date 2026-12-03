# SPDX-License-Identifier: MIT
# Copyright (c) 2015-2026 Tomislav Radanovic

# A game with native code: a game module and the app::register_modules
# that offers it to the application (src/game.cpp), on the runner's
# main(), with the scene its project starts from in content/. It uses none
# of the engine's optional features (FEATURES names none), so it builds
# and runs on an engine without physics, audio or scripting.
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/native_game")
alpha_add_game(alpha_consumer_native
    PROJECT project.json
    CONTENT content
    SOURCES src/game.cpp
    FEATURES
    MIN_VERSION 0.1)
