// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file mtl_mesh_dispatch.hpp
 * @brief The Metal backend's mesh pipeline rules: the render stages a
 *        bound resource is read in, and where each indirect launch's
 *        arguments are.
 *
 * A mesh pipeline's task stage is a Metal object function and its mesh
 * stage a mesh function; a resource a bind group refers to is made
 * resident for the render stages its layout names. A layout names the
 * vertex stage by default (@c shader_stages_default), which a mesh
 * pipeline has none of: there it stands for the object and mesh stages.
 * An indirect launch is three uint32s, Metal's
 * @c MTLDispatchThreadgroupsIndirectArguments as it is Vulkan's
 * @c VkDrawMeshTasksIndirectCommandEXT. The rules run without a device and
 * are unit-tested on every platform.
 */

#pragma once

#include <cstddef>
#include <cstdint>

#include <rendering_engine/gpu/types.hpp>

namespace rendering_engine::gpu::backend::metal
{
    /** @brief Metal's render stages, as @c MTL::RenderStages bits. */
    constexpr uint32_t render_stage_vertex = 1u << 0;
    constexpr uint32_t render_stage_fragment = 1u << 1;
    constexpr uint32_t render_stage_object = 1u << 3;
    constexpr uint32_t render_stage_mesh = 1u << 4;

    /** @brief The bytes of one indirect launch: its three threadgroup counts. */
    constexpr uint32_t mesh_draw_arguments_size = 12;

    /**
     * @brief The render stages, as @c MTL::RenderStages bits, that a
     *        resource read by @p stages is used in, for a pipeline that is a
     *        mesh pipeline when @p mesh_pipeline is set: the vertex stage
     *        stands for the object and mesh stages there, and stages that
     *        name no render stage stand for every render stage of the
     *        pipeline.
     */
    uint32_t render_stages_for(shader_stages stages, bool mesh_pipeline) noexcept;

    /**
     * @brief The byte offset of indirect launch @p index of records
     *        @p stride bytes apart from @p offset; a stride below one
     *        launch's arguments reads as packed records.
     */
    size_t mesh_draw_record_offset(size_t offset, uint32_t index, uint32_t stride) noexcept;
} // namespace rendering_engine::gpu::backend::metal
