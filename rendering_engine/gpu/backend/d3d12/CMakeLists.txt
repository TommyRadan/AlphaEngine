# SPDX-License-Identifier: MIT
# Copyright (c) 2015-2026 Tomislav Radanovic

# The layout's descriptor tables, the mesh shader rules, the copy footprints,
# the deferred releases and the report of device-removal breadcrumbs run
# without a device and are built, and unit-tested, on every platform; the
# backend itself with ALPHAENGINE_WITH_D3D12 (Windows).
target_sources(alpha_rhi PRIVATE
    d3d12_breadcrumbs.cpp
    d3d12_breadcrumbs.hpp
    d3d12_copy_footprint.cpp
    d3d12_copy_footprint.hpp
    d3d12_deferred_releases.cpp
    d3d12_deferred_releases.hpp
    d3d12_layout_tables.cpp
    d3d12_layout_tables.hpp
    d3d12_mesh_dispatch.cpp
    d3d12_mesh_dispatch.hpp
)

if(ALPHAENGINE_WITH_D3D12)
    target_sources(alpha_rhi PRIVATE
        d3d12_command_encoder.cpp
        d3d12_command_encoder.hpp
        d3d12_common.cpp
        d3d12_common.hpp
        d3d12_debug.cpp
        d3d12_debug.hpp
        d3d12_descriptor_heap.cpp
        d3d12_descriptor_heap.hpp
        d3d12_device.cpp
        d3d12_device.hpp
        d3d12_device_acceleration_structure.cpp
        d3d12_device_bind_group.cpp
        d3d12_device_buffer.cpp
        d3d12_device_pipeline.cpp
        d3d12_device_query.cpp
        d3d12_device_shader.cpp
        d3d12_device_states.cpp
        d3d12_device_texture.cpp
        d3d12_factory.cpp
        d3d12_frame.cpp
        d3d12_frame.hpp
        d3d12_overlay_renderer.cpp
        d3d12_pipeline_cache.cpp
        d3d12_pipeline_cache.hpp
        d3d12_resources.hpp
        d3d12_swapchain.cpp
        d3d12_swapchain.hpp
        d3d12_transfer.cpp
        d3d12_transfer.hpp
        d3d12_translate.cpp
        d3d12_translate.hpp
    )

    target_link_libraries(alpha_rhi PRIVATE d3d12 dxgi dxguid)

    # The debug layer's default (graphics.d3d12_debug_layer = auto): on in the
    # unoptimised Debug configuration, off in every other.
    target_compile_definitions(alpha_rhi PRIVATE
        ALPHAENGINE_D3D12_DEBUG_LAYER_DEFAULT=$<IF:$<CONFIG:Debug>,1,0>)
endif()
