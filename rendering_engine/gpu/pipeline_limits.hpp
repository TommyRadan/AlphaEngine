// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file pipeline_limits.hpp
 * @brief The bindings each stage of a pipeline reaches, by kind, and the
 *        check of them against a device's per-stage limits.
 *
 * A device caps how many sampled textures, samplers, storage buffers,
 * storage textures and uniform buffers one shader stage may reach
 * (@ref device_limits; WebGPU's defaults are 16, 16, 8, 4 and 12). A
 * pipeline over a cap fails in the driver, far from the pass that made it,
 * so a backend counts each stage's bindings from the shader it reflects
 * (@ref count_stage_bindings, or its own reflection, as the WebGPU
 * backend's of WGSL) and refuses the pipeline before it builds it
 * (@ref check_pipeline_limits), naming the stage and the kind.
 *
 * Device-free.
 */

#pragma once

#include <cstdint>
#include <span>
#include <string>
#include <string_view>

#include <rendering_engine/gpu/device.hpp>
#include <rendering_engine/gpu/spirv_reflection.hpp>

namespace rendering_engine::gpu
{
    /** @brief The bindings one stage of a pipeline reaches, by kind; each group and binding counts once. */
    struct stage_binding_counts
    {
        shader_stage stage{shader_stage::vertex};
        uint32_t sampled_textures{0};
        uint32_t samplers{0};
        uint32_t storage_buffers{0};
        uint32_t storage_textures{0};
        uint32_t uniform_buffers{0};
    };

    /**
     * @brief Counts what a stage's SPIR-V module binds: a combined texture
     *        and sampler as one of each, an acceleration structure not at
     *        all (no device caps it per stage here).
     */
    stage_binding_counts count_stage_bindings(shader_stage stage, const shader_reflection& reflection);

    /**
     * @brief Checks every stage's bindings against @p limits; a limit of 0
     *        is one the backend does not state, which nothing is held to.
     * @param pipeline The pipeline's name for the message, a shader's say.
     * @return Every kind over its limit, one per line, naming the pipeline,
     *         the stage, the count and the limit; empty when all fit.
     */
    std::string check_pipeline_limits(std::string_view pipeline,
                                      std::span<const stage_binding_counts> stages,
                                      const device_limits& limits);
} // namespace rendering_engine::gpu
