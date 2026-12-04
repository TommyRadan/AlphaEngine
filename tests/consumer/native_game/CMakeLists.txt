# SPDX-License-Identifier: MIT
# Copyright (c) 2015-2026 Tomislav Radanovic

# A game with native code: a game module (src/module.cpp) and the
# app::register_modules that offers it to the application (src/game.cpp),
# on the runner's main(), with the scene its project starts from in
# content/ and a material type of its own, whose shader is content too
# (content/shaders/consumer/glow.hlsl). Its Release build runs on the
# shader variants the engine's manifest and the game's, variants.json
# beside project.json, list, which alpha_add_game() compiles into its
# table. It names the consumer greeter plugin (../plugins/), whose module
# its project installs and whose settings section its project sets. Packaged (alpha_package_game()) as the executable and its cooked
# content, which run with no shader compiler. It uses none of the
# engine's optional features (FEATURES names none), so it builds and runs
# on an engine without physics, audio or scripting.
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/native_game")
alpha_add_game(alpha_consumer_native
    PROJECT project.json
    CONTENT content
    SOURCES src/game.cpp src/module.cpp
    FEATURES
    PLUGINS consumer_greeter
    MIN_VERSION 0.1)
alpha_package_game(alpha_consumer_native)
