# SPDX-License-Identifier: MIT
# Copyright (c) 2015-2026 Tomislav Radanovic

# The gameplay framework: game modes, the game's state, player controllers,
# spawning and the camera manager.
target_sources(alpha_world PRIVATE
    camera_manager.cpp
    camera_manager.hpp
    game_framework.cpp
    game_framework.hpp
    game_mode.cpp
    game_mode.hpp
    gameplay_settings.cpp
    gameplay_settings.hpp
    player_controller.cpp
    player_controller.hpp
)
