# SPDX-License-Identifier: MIT
# Copyright (c) 2015-2026 Tomislav Radanovic

target_sources(alpha_rhi PRIVATE
    bind_group.hpp
    bindless.cpp
    bindless.hpp
    buffer.hpp
    command_encoder.cpp
    command_encoder.hpp
    coordinate_convention.cpp
    coordinate_convention.hpp
    device.cpp
    device.hpp
    factory.cpp
    frame_regions.hpp
    handle.hpp
    overlay_renderer.cpp
    overlay_renderer.hpp
    pipeline.hpp
    precompiled_shaders.hpp
    render_target.hpp
    resource_state.cpp
    resource_state.hpp
    sampler_cache.cpp
    sampler_cache.hpp
    shader.hpp
    shader_bindings.hpp
    shader_compiler.cpp
    shader_compiler.hpp
    shader_compiler_dxc.cpp
    shader_compiler_dxc.hpp
    shader_dxil_reflection.cpp
    shader_dxil_reflection.hpp
    shader_dxil_rewrite.cpp
    shader_dxil_rewrite.hpp
    shader_hot_reload.cpp
    shader_hot_reload.hpp
    shader_library.cpp
    shader_library.hpp
    shader_library_generators.hpp
    slab_allocator.cpp
    slab_allocator.hpp
    spirv_reflection.cpp
    spirv_reflection.hpp
    staging_pages.cpp
    staging_pages.hpp
    surface.hpp
    texture.hpp
    types.hpp
    upload_ring.cpp
    upload_ring.hpp
    vertex_input.cpp
    vertex_input.hpp
)

add_subdirectory(backend)
