// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/gpu/pipeline_limits.hpp>

#include <set>
#include <utility>

namespace rendering_engine::gpu
{
    namespace
    {
        const char* stage_name(shader_stage stage)
        {
            switch (stage)
            {
            case shader_stage::vertex:
                return "vertex";
            case shader_stage::fragment:
                return "fragment";
            case shader_stage::geometry:
                return "geometry";
            case shader_stage::tessellation_control:
                return "tessellation control";
            case shader_stage::tessellation_evaluation:
                return "tessellation evaluation";
            case shader_stage::compute:
                return "compute";
            case shader_stage::task:
                return "task";
            case shader_stage::mesh:
                return "mesh";
            }
            return "shader";
        }

        void check_kind(std::string& problems,
                        std::string_view pipeline,
                        const stage_binding_counts& stage,
                        const char* kind,
                        uint32_t count,
                        uint32_t limit)
        {
            if (limit == 0 || count <= limit)
            {
                return;
            }
            problems += std::string{pipeline} + ": the " + stage_name(stage.stage) + " stage reaches " +
                        std::to_string(count) + " " + kind + ", over the device's " + std::to_string(limit) +
                        " per stage\n";
        }
    } // namespace

    stage_binding_counts count_stage_bindings(shader_stage stage, const shader_reflection& reflection)
    {
        stage_binding_counts counts{};
        counts.stage = stage;
        std::set<std::pair<uint32_t, uint32_t>> seen;
        for (const reflected_binding& binding : reflection.bindings)
        {
            if (!seen.emplace(binding.group, binding.binding).second)
            {
                continue;
            }
            switch (binding.kind)
            {
            case reflected_kind::uniform_buffer:
                ++counts.uniform_buffers;
                break;
            case reflected_kind::storage_buffer:
                ++counts.storage_buffers;
                break;
            case reflected_kind::texture:
                ++counts.sampled_textures;
                break;
            case reflected_kind::storage_texture:
                ++counts.storage_textures;
                break;
            case reflected_kind::sampler:
                ++counts.samplers;
                break;
            case reflected_kind::combined_texture_sampler:
                ++counts.sampled_textures;
                ++counts.samplers;
                break;
            case reflected_kind::acceleration_structure:
                break;
            }
        }
        return counts;
    }

    std::string check_pipeline_limits(std::string_view pipeline,
                                      std::span<const stage_binding_counts> stages,
                                      const device_limits& limits)
    {
        std::string problems;
        for (const stage_binding_counts& stage : stages)
        {
            check_kind(problems,
                       pipeline,
                       stage,
                       "sampled textures",
                       stage.sampled_textures,
                       limits.max_sampled_textures_per_stage);
            check_kind(problems, pipeline, stage, "samplers", stage.samplers, limits.max_samplers_per_stage);
            check_kind(problems,
                       pipeline,
                       stage,
                       "storage buffers",
                       stage.storage_buffers,
                       limits.max_storage_buffers_per_stage);
            check_kind(problems,
                       pipeline,
                       stage,
                       "storage textures",
                       stage.storage_textures,
                       limits.max_storage_textures_per_stage);
            check_kind(problems,
                       pipeline,
                       stage,
                       "uniform buffers",
                       stage.uniform_buffers,
                       limits.max_uniform_buffers_per_stage);
        }
        return problems;
    }
} // namespace rendering_engine::gpu
