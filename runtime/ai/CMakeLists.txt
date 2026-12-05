# SPDX-License-Identifier: MIT
# Copyright (c) 2015-2026 Tomislav Radanovic

# Behaviour trees: the tree instance, its blackboard and the tasks and
# conditions its leaves run.
target_sources(alpha_world PRIVATE
    behavior_tree.cpp
    behavior_tree.hpp
    blackboard.cpp
    blackboard.hpp
)
