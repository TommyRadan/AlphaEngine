// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file command_encoder.cpp
 * @brief Anchor for the @ref rendering_engine::gpu::command_encoder
 *        and @ref rendering_engine::gpu::render_pass_encoder abstract
 *        interfaces — defines the out-of-line virtual destructors so
 *        the vtables and typeinfos are emitted in this single
 *        translation unit instead of every TU that includes
 *        @c command_encoder.hpp.
 */

#include <rendering_engine/gpu/command_encoder.hpp>

#include <core/log.hpp>

namespace rendering_engine::gpu
{
    render_pass_encoder::~render_pass_encoder() = default;

    void render_pass_encoder::draw_mesh_tasks(uint32_t /*x*/, uint32_t /*y*/, uint32_t /*z*/)
    {
        LOG_ERR("draw_mesh_tasks: this device has no mesh shaders");
    }

    void render_pass_encoder::draw_mesh_tasks_indirect(buffer /*indirect_buffer*/,
                                                       size_t /*offset*/,
                                                       uint32_t /*draw_count*/,
                                                       uint32_t /*stride*/)
    {
        LOG_ERR("draw_mesh_tasks_indirect: this device has no mesh shaders");
    }

    void render_pass_encoder::draw_mesh_tasks_indirect_count(buffer /*indirect_buffer*/,
                                                             size_t /*offset*/,
                                                             buffer /*count_buffer*/,
                                                             size_t /*count_offset*/,
                                                             uint32_t /*max_draw_count*/,
                                                             uint32_t /*stride*/)
    {
        LOG_ERR("draw_mesh_tasks_indirect_count: this device has no mesh shaders");
    }

    void render_pass_encoder::set_shading_rate(shading_rate /*rate*/, bool /*use_image*/) {}

    compute_pass_encoder::~compute_pass_encoder() = default;

    command_encoder::~command_encoder() = default;

    void command_encoder::build_bottom_level(acceleration_structure /*target*/,
                                             acceleration_structure_build_mode /*mode*/)
    {
        LOG_ERR("build_bottom_level: this device has no acceleration structures");
    }

    void command_encoder::build_top_level(acceleration_structure /*target*/,
                                          std::span<const acceleration_structure_instance> /*instances*/,
                                          acceleration_structure_build_mode /*mode*/)
    {
        LOG_ERR("build_top_level: this device has no acceleration structures");
    }

    void command_encoder::compact_acceleration_structure(acceleration_structure /*target*/,
                                                         acceleration_structure /*source*/)
    {
        LOG_ERR("compact_acceleration_structure: this device has no acceleration structures");
    }
} // namespace rendering_engine::gpu
