# SPDX-License-Identifier: MIT
# Copyright (c) 2015-2026 Tomislav Radanovic

target_sources(alpha_rhi PRIVATE
    handle_pool.hpp
)

# The null backend, in every build: a device with no GPU behind it, which a
# headless engine (a dedicated server) and the unit tests run on.
add_subdirectory(null)

# Each backend the build has (cmake/features.cmake): Vulkan wherever it is
# on, Direct3D 12 on Windows alone and Metal on Apple platforms alone; a
# backend setting the build lacks falls back to the build's default
# backend (gpu::backend_available). The Direct3D 12 and Metal directories
# are entered everywhere for their device-free layout code (the descriptor
# tables, the argument-buffer layout), and build the backends themselves
# only with ALPHAENGINE_WITH_D3D12 and ALPHAENGINE_WITH_METAL.
if(ALPHAENGINE_WITH_VULKAN)
    add_subdirectory(vulkan)
endif()
add_subdirectory(d3d12)
add_subdirectory(metal)
if(ALPHAENGINE_WITH_WEBGPU)
    add_subdirectory(webgpu)
endif()
