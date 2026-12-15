# SPDX-License-Identifier: MIT
# Copyright (c) 2015-2026 Tomislav Radanovic

# Mass crowds: agents kept as packed arrays outside the scene graph, the
# lanes and flow fields they follow, and, with the engine's physics, the
# flow fields' grids from the navigation mesh.
target_sources(alpha_world PRIVATE
    crowd_world.cpp
    crowd_world.hpp
    display_bands.hpp
    flow_field.cpp
    flow_field.hpp
    gaits.cpp
    gaits.hpp
    lane_network.cpp
    lane_network.hpp
)
if(ALPHAENGINE_WITH_PHYSICS)
    target_sources(alpha_world PRIVATE crowd_navigation.cpp crowd_navigation.hpp)
endif()
