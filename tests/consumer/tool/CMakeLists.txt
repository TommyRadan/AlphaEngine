# SPDX-License-Identifier: MIT
# Copyright (c) 2015-2026 Tomislav Radanovic

# A tool built on the engine through the tools contract alone (see
# cmake/AlphaEngineGame.cmake), laid out as an editor's repository lays
# out its own:
#
#   consumer_tool              the tool, a runtime::tool that counts the
#                              frames it sees and leaves the game in play,
#                              against AlphaEngine::tools, and draws an
#                              ImGui window over every frame through
#                              AlphaEngine::imgui's SDL3 platform backend
#                              and the GPU device's overlay renderer
#   alpha_consumer_tool        a game defined with alpha_add_game(...
#                              NO_MAIN) whose main() registers the tool,
#                              running the Lua game's project
#   alpha_consumer_tool_tests  the tool's unit tests, which link
#                              AlphaEngine::tools without
#                              AlphaEngine::Engine
#
# The parent adds this directory in the tools configurations (Debug,
# Development), against the static or the shared engine.
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/tool")

add_library(consumer_tool STATIC src/consumer_tool.cpp src/consumer_tool.hpp)
target_include_directories(consumer_tool PUBLIC src)
target_link_libraries(consumer_tool PUBLIC AlphaEngine::tools PRIVATE AlphaEngine::imgui)

alpha_add_game(alpha_consumer_tool
    PROJECT ../lua_game/project.json
    CONTENT ../lua_game/content
    SOURCES src/main.cpp
    NO_MAIN)
target_link_libraries(alpha_consumer_tool PRIVATE consumer_tool)

add_executable(alpha_consumer_tool_tests src/tool_tests.cpp)
target_link_libraries(alpha_consumer_tool_tests PRIVATE consumer_tool)
alpha_windows_manifest(alpha_consumer_tool_tests)

# The engine's warnings hold for the tool's code as for its own: the
# executable alpha_add_game() defines takes them, and the tool's other
# targets take them here.
foreach(target IN ITEMS consumer_tool alpha_consumer_tool_tests)
    alpha_target_settings(${target})
endforeach()
