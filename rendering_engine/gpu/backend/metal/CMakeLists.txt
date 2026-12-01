# SPDX-License-Identifier: MIT
# Copyright (c) 2015-2026 Tomislav Radanovic

# The binding model's argument layout runs without a device and is built,
# and unit-tested, on every platform; the backend itself on Apple platforms.
target_sources(alpha_rhi PRIVATE
    mtl_argument_layout.cpp
    mtl_argument_layout.hpp
)

if(APPLE)
    target_sources(alpha_rhi PRIVATE
        mtl_command_encoder.cpp
        mtl_command_encoder.hpp
        mtl_device.cpp
        mtl_device.hpp
        mtl_factory.cpp
        mtl_metal_cpp.cpp
        mtl_overlay_renderer.cpp
        mtl_overlay_renderer.hpp
    )
endif()
