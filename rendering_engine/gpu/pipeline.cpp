// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/gpu/pipeline.hpp>

namespace rendering_engine::gpu
{
    std::string mesh_pipeline_problems(const pipeline_descriptor& descriptor)
    {
        std::string problems;
        const auto add = [&problems](const char* problem)
        {
            if (!problems.empty())
            {
                problems += "; ";
            }
            problems += problem;
        };
        if (!descriptor.mesh_shader.valid())
        {
            if (descriptor.task_shader.valid())
            {
                add("a task stage needs a mesh stage after it");
            }
            return problems;
        }
        if (descriptor.vertex_shader.valid())
        {
            add("a mesh pipeline has no vertex stage");
        }
        if (descriptor.geometry_shader.valid() || descriptor.tessellation_control_shader.valid() ||
            descriptor.tessellation_evaluation_shader.valid())
        {
            add("a mesh pipeline has no geometry or tessellation stage");
        }
        if (!descriptor.vertex_buffers.empty())
        {
            add("a mesh pipeline reads no vertex buffers");
        }
        if (descriptor.topology != primitive_topology::triangles)
        {
            add("a mesh pipeline draws triangles");
        }
        return problems;
    }
} // namespace rendering_engine::gpu
