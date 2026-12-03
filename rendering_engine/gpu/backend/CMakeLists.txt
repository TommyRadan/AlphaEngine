# SPDX-License-Identifier: MIT
# Copyright (c) 2015-2026 Tomislav Radanovic

target_sources(alpha_rhi PRIVATE
    handle_pool.hpp
)

# Each backend the build has (cmake/features.cmake): Vulkan wherever it is
# on, Direct3D 12 on Windows alone and Metal on Apple platforms alone; a
# backend setting the build lacks falls back to the build's default
# backend (gpu::backend_available). The Metal directory is entered
# everywhere for its device-free argument-buffer layout, and builds the
# backend itself only with ALPHAENGINE_WITH_METAL.
if(ALPHAENGINE_WITH_VULKAN)
    add_subdirectory(vulkan)
endif()
if(ALPHAENGINE_WITH_D3D12)
    add_subdirectory(d3d12)
endif()
add_subdirectory(metal)
