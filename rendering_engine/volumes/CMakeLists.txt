# SPDX-License-Identifier: MIT
# Copyright (c) 2015-2026 Tomislav Radanovic

target_sources(alpha_render PRIVATE
    fluid.hpp
    fluid_simulation.cpp
    fluid_simulation.hpp
    fluid_simulator.cpp
    fluid_simulator.hpp
    packed_volumes.cpp
    packed_volumes.hpp
    volume.cpp
    volume.hpp
    volume_grids.cpp
    volume_grids.hpp
)
