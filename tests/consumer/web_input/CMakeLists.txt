# SPDX-License-Identifier: MIT
# Copyright (c) 2015-2026 Tomislav Radanovic

# The web build's input check: a scene whose script logs each browser event
# it hears (content/scripts/input_log.lua), which scripts/run_web_game.mjs
# drives with the steps of input.json (a click, a key, a touch, the pointer
# lock left, the tab hidden and shown) and checks the log of. Built for the
# web alone; it needs the engine's Lua scripting.
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/web_input")
alpha_add_game(alpha_consumer_web_input
    PROJECT project.json
    FEATURES scripting)
