# SPDX-License-Identifier: MIT
# Copyright (c) 2015-2026 Tomislav Radanovic

target_sources(alpha_rhi PRIVATE
    handle_pool.hpp
)

add_subdirectory(vulkan)

# Direct3D 12 exists on Windows alone and Metal on Apple platforms alone;
# elsewhere their backend settings fall back to Vulkan
# (gpu::backend_available).
if(WIN32)
    add_subdirectory(d3d12)
endif()
if(APPLE)
    add_subdirectory(metal)
endif()
