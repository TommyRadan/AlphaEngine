# SPDX-License-Identifier: MIT
# Copyright (c) 2015-2026 Tomislav Radanovic

# A game of scene files and Lua scripts alone: alpha_add_game() with no
# SOURCES gives it the runner's main() and an app::register_modules that
# registers nothing. The project's content root, content/ beside
# project.json, is the default CONTENT. Its HUD draws with the engine's
# built-in font, which alpha_add_game() points the project at. Its scripts
# need the engine's Lua scripting, and nothing else of the optional
# features.
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/lua_game")
alpha_add_game(alpha_consumer_lua
    PROJECT project.json
    FEATURES scripting)
# Its dedicated server: the same project, headless (no window, GPU or audio
# device), beside the game, which shares the project.json both write.
alpha_add_game(alpha_consumer_lua_server
    SERVER
    PROJECT project.json
    FEATURES scripting)
# Packaged with its cooked content packed into one archive, content.apak,
# and its server likewise, on its own (scripts/server.Dockerfile builds a
# container image of it).
alpha_package_game(alpha_consumer_lua ARCHIVE)
alpha_package_game(alpha_consumer_lua_server ARCHIVE)
