# SPDX-License-Identifier: MIT
# Copyright (c) 2015-2026 Tomislav Radanovic

# Navigation meshes, path queries and the crowd (Recast, Detour and
# DetourCrowd), built from the scene's colliders: with the engine's physics.
target_sources(alpha_world PRIVATE
    navigation_settings.cpp
    navigation_settings.hpp
    navigation_world.cpp
    navigation_world.hpp
)
