# SPDX-License-Identifier: MIT
# Copyright (c) 2015-2026 Tomislav Radanovic

# The WebGPU backend, on native Dawn (cmake/webgpu.cmake), with the build's
# WebGPU backend option (ALPHAENGINE_WITH_WEBGPU).
target_sources(alpha_rhi PRIVATE
    wgpu_command_encoder.cpp
    wgpu_command_encoder.hpp
    wgpu_device.cpp
    wgpu_device.hpp
    wgpu_device_pipeline.cpp
    wgpu_device_texture.cpp
    wgpu_factory.cpp
    wgpu_translate.cpp
    wgpu_translate.hpp
)

# The web build runs on the browser's WebGPU through emdawnwebgpu, which has
# no Tint: its shaders are the table's WGSL.
if(EMSCRIPTEN)
    return()
endif()

target_sources(alpha_rhi PRIVATE wgpu_tint.cpp)

# Tint's API, which Dawn's library holds, for the translation of SPIR-V to
# WGSL (its headers are on alpha_rhi's path, cmake/webgpu.cmake), compiled
# with the build settings Tint's own sources are.
set_source_files_properties(wgpu_tint.cpp TARGET_DIRECTORY alpha_rhi PROPERTIES
    COMPILE_DEFINITIONS "$<TARGET_PROPERTY:tint_api,COMPILE_DEFINITIONS>")
