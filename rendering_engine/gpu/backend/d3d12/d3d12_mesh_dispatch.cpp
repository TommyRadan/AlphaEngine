// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/gpu/backend/d3d12/d3d12_mesh_dispatch.hpp>

#include <algorithm>

namespace rendering_engine::gpu::backend::d3d12
{
    bool
    mesh_shaders_supported(uint32_t highest_shader_model, uint32_t mesh_shader_tier, bool software_adapter) noexcept
    {
        return !software_adapter && highest_shader_model >= mesh_shader_model && mesh_shader_tier >= mesh_shader_tier_1;
    }

    bool mesh_dispatch_fits(uint32_t x, uint32_t y, uint32_t z) noexcept
    {
        if (x > max_mesh_dispatch_dimension || y > max_mesh_dispatch_dimension || z > max_mesh_dispatch_dimension)
        {
            return false;
        }
        return uint64_t{x} * y * z <= max_mesh_dispatch_groups;
    }

    uint32_t mesh_dispatch_stride(uint32_t stride) noexcept
    {
        return std::max(stride, mesh_dispatch_arguments_size);
    }
} // namespace rendering_engine::gpu::backend::d3d12
