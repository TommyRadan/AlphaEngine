// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file d3d12_resources.hpp
 * @brief The records behind the Direct3D 12 device's resource handles.
 *
 * Internal to the backend. Every handle the device hands out names one of
 * these in a @ref handle_pool. A record keeps the descriptor it was
 * created from; the native objects behind buffers, textures and
 * pipelines are filled in by the files that create them. A buffer keeps
 * a CPU copy of its contents, which @c device::write_buffer writes and
 * @c device::read_buffer reads, until it has GPU memory of its own.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include <rendering_engine/gpu/bind_group.hpp>
#include <rendering_engine/gpu/buffer.hpp>
#include <rendering_engine/gpu/handle.hpp>
#include <rendering_engine/gpu/render_target.hpp>
#include <rendering_engine/gpu/shader.hpp>
#include <rendering_engine/gpu/texture.hpp>
#include <rendering_engine/gpu/types.hpp>

namespace rendering_engine::gpu::backend::d3d12
{
    struct d3d12_buffer
    {
        buffer_descriptor descriptor{};
        std::vector<std::byte> contents;
    };

    struct d3d12_texture
    {
        texture_descriptor descriptor{};
        /** @brief Allocated by a render target, which destroys it with itself. */
        bool owned_by_render_target{false};
    };

    struct d3d12_sampler
    {
        sampler_descriptor descriptor{};
    };

    struct d3d12_shader_module
    {
        shader_stage stage{shader_stage::vertex};
    };

    struct d3d12_bind_group_layout
    {
        bind_group_layout_descriptor descriptor{};
    };

    struct d3d12_pipeline
    {
        bool compute{false};
    };

    struct d3d12_bind_group
    {
        bind_group_layout layout{};
    };

    struct d3d12_query_set
    {
        uint32_t count{0};
    };

    struct d3d12_memory_heap
    {
        uint64_t size{0};
    };

    struct d3d12_render_target
    {
        bool is_swapchain{false};
        uint32_t width{0};
        uint32_t height{0};
        uint32_t sample_count{1};
        /** @brief The colour attachments, allocated or imported, in location order. */
        std::vector<texture> color;
        texture depth{};
        bool has_depth{false};
    };
} // namespace rendering_engine::gpu::backend::d3d12
