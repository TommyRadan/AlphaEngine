# SPDX-License-Identifier: MIT
# Copyright (c) 2015-2026 Tomislav Radanovic

# The binding model's argument layout and the mesh pipeline rules run
# without a device and are built, and unit-tested, on every platform; the
# backend itself with ALPHAENGINE_WITH_METAL (Apple platforms).
target_sources(alpha_rhi PRIVATE
    mtl_argument_layout.cpp
    mtl_argument_layout.hpp
    mtl_mesh_dispatch.cpp
    mtl_mesh_dispatch.hpp
)

if(ALPHAENGINE_WITH_METAL)
    target_sources(alpha_rhi PRIVATE
        mtl_command_encoder.cpp
        mtl_command_encoder.hpp
        mtl_device.cpp
        mtl_device.hpp
        mtl_device_acceleration_structure.cpp
        mtl_device_buffer.cpp
        mtl_device_pipeline.cpp
        mtl_device_texture.cpp
        mtl_factory.cpp
        mtl_metal_cpp.cpp
        mtl_overlay_renderer.cpp
        mtl_overlay_renderer.hpp
        mtl_shader_translate.cpp
        mtl_shader_translate.hpp
        mtl_translate.cpp
        mtl_translate.hpp
    )
endif()
