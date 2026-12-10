# SPDX-License-Identifier: MIT
# Copyright (c) 2015-2026 Tomislav Radanovic

# Behaviour trees: the tree instance, its blackboard and the tasks and
# conditions its leaves run; environment queries, whose physics and
# navigation tests pass every candidate without the engine's physics.
target_sources(alpha_world PRIVATE
    behavior_tree.cpp
    behavior_tree.hpp
    blackboard.cpp
    blackboard.hpp
    env_query.cpp
    env_query.hpp
)

# Perception, whose lines of sight are the physics world's raycasts: with
# the engine's physics.
if(ALPHAENGINE_WITH_PHYSICS)
    target_sources(alpha_world PRIVATE
        perception.cpp
        perception.hpp
    )
endif()
