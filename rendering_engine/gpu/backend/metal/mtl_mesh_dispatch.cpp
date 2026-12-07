// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/gpu/backend/metal/mtl_mesh_dispatch.hpp>

#include <algorithm>

namespace rendering_engine::gpu::backend::metal
{
    uint32_t render_stages_for(shader_stages stages, bool mesh_pipeline) noexcept
    {
        uint32_t render = 0;
        if ((stages & shader_stages_vertex) != 0u)
        {
            render |= mesh_pipeline ? render_stage_object | render_stage_mesh : render_stage_vertex;
        }
        if ((stages & shader_stages_fragment) != 0u)
        {
            render |= render_stage_fragment;
        }
        if (mesh_pipeline && (stages & shader_stages_task) != 0u)
        {
            render |= render_stage_object;
        }
        if (mesh_pipeline && (stages & shader_stages_mesh) != 0u)
        {
            render |= render_stage_mesh;
        }
        if (render != 0)
        {
            return render;
        }
        return mesh_pipeline ? render_stage_object | render_stage_mesh | render_stage_fragment
                             : render_stage_vertex | render_stage_fragment;
    }

    size_t mesh_draw_record_offset(size_t offset, uint32_t index, uint32_t stride) noexcept
    {
        return offset + static_cast<size_t>(index) * std::max(stride, mesh_draw_arguments_size);
    }
} // namespace rendering_engine::gpu::backend::metal
