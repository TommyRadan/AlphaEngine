# SPDX-License-Identifier: MIT
# Copyright (c) 2015-2026 Tomislav Radanovic

target_sources(alpha_rhi PRIVATE
    handle_pool.hpp
)

add_subdirectory(vulkan)

# Direct3D 12 exists on Windows alone; elsewhere its backend setting falls
# back to Vulkan (gpu::backend_available). The Metal directory is entered
# everywhere for its device-free argument-buffer layout, and builds the
# backend itself for Apple platforms alone.
if(WIN32)
    add_subdirectory(d3d12)
endif()
add_subdirectory(metal)
