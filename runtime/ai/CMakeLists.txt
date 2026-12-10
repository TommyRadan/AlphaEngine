# SPDX-License-Identifier: MIT
# Copyright (c) 2015-2026 Tomislav Radanovic

# Behaviour trees: the tree instance, its blackboard and the tasks and
# conditions its leaves run; environment queries, whose physics and
# navigation tests pass every candidate without the engine's physics;
# state trees, whose leaves are the behaviour trees'; smart objects, whose
# use walks with a navigation agent only with the engine's physics; utility
# scoring, whose perception inputs read nothing without the engine's physics.
target_sources(alpha_world PRIVATE
    ai_recorder.cpp
    ai_recorder.hpp
    behavior_tree.cpp
    behavior_tree.hpp
    blackboard.cpp
    blackboard.hpp
    env_query.cpp
    env_query.hpp
    smart_objects.cpp
    smart_objects.hpp
    state_tree.cpp
    state_tree.hpp
    utility.cpp
    utility.hpp
)

# Perception, whose lines of sight are the physics world's raycasts: with
# the engine's physics.
if(ALPHAENGINE_WITH_PHYSICS)
    target_sources(alpha_world PRIVATE
        perception.cpp
        perception.hpp
    )
endif()
