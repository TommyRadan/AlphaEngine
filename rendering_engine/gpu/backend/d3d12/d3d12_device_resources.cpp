// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file d3d12_device_resources.cpp
 * @brief @c d3d12_device: the resource families — buffers, textures,
 *        samplers, shader modules, layouts, pipelines, bind groups,
 *        queries, memory heaps and render targets — as records behind
 *        valid handles.
 */

#define LOG_CATEGORY "gpu"

#include <rendering_engine/gpu/backend/d3d12/d3d12_device.hpp>

#include <algorithm>
#include <cstring>
#include <optional>

#include <core/log.hpp>

namespace rendering_engine::gpu::backend::d3d12
{
    namespace
    {
        // The alignment Direct3D 12 places a texture at in a heap.
        constexpr uint64_t texture_placement_alignment = D3D12_DEFAULT_RESOURCE_PLACEMENT_ALIGNMENT;

        uint64_t texture_bytes(const texture_descriptor& descriptor)
        {
            const uint32_t levels = effective_mip_level_count(descriptor);
            const uint32_t layers = effective_array_layers(descriptor.dimension, descriptor.array_layers);
            const uint32_t samples = std::max(descriptor.sample_count, 1u);
            uint64_t total = 0;
            uint32_t width = std::max(descriptor.width, 1u);
            uint32_t height = std::max(descriptor.height, 1u);
            uint32_t depth = std::max(descriptor.depth, 1u);
            for (uint32_t level = 0; level < levels; ++level)
            {
                total += texture_image_bytes(descriptor.format, width, height, depth);
                width = std::max(width / 2, 1u);
                height = std::max(height / 2, 1u);
                depth = std::max(depth / 2, 1u);
            }
            return total * layers * samples;
        }
    } // namespace

    // -- Buffers ------------------------------------------------------------

    buffer d3d12_device::create_buffer(const buffer_descriptor& descriptor)
    {
        if (descriptor.size == 0)
        {
            LOG_ERR("d3d12: create_buffer with a size of 0");
            return {};
        }
        d3d12_buffer record{};
        record.descriptor = descriptor;
        record.descriptor.initial_data = nullptr;
        record.contents.resize(descriptor.size);
        if (descriptor.initial_data != nullptr)
        {
            std::memcpy(record.contents.data(), descriptor.initial_data, descriptor.size);
        }
        return buffer{m_buffers.insert(std::move(record))};
    }

    void d3d12_device::destroy(buffer handle)
    {
        m_buffers.remove(handle.id);
    }

    void d3d12_device::write_buffer(buffer buffer_handle, const void* data, size_t size, size_t offset)
    {
        d3d12_buffer* record = m_buffers.lookup(buffer_handle.id);
        if (record == nullptr || data == nullptr || offset > record->contents.size() ||
            size > record->contents.size() - offset)
        {
            LOG_ERR("d3d12: write_buffer of %zu bytes at %zu is outside the buffer", size, offset);
            return;
        }
        std::memcpy(record->contents.data() + offset, data, size);
    }

    bool d3d12_device::read_buffer(buffer buffer_handle, void* out, size_t size, size_t offset)
    {
        const d3d12_buffer* record = m_buffers.lookup(buffer_handle.id);
        if (record == nullptr || record->descriptor.hint != buffer_usage_hint::stream_data || out == nullptr ||
            offset > record->contents.size() || size > record->contents.size() - offset)
        {
            return false;
        }
        std::memcpy(out, record->contents.data() + offset, size);
        return true;
    }

    upload_allocation d3d12_device::allocate_upload(size_t size)
    {
        if (m_upload_data == nullptr)
        {
            return {};
        }
        const std::lock_guard lock{m_upload_mutex};
        const std::optional<size_t> offset = m_upload_ring.allocate(size, m_limits.uniform_buffer_offset_alignment);
        if (!offset)
        {
            if (!m_upload_full_logged)
            {
                m_upload_full_logged = true;
                LOG_ERR("d3d12: allocate_upload: %zu bytes do not fit the %zu-byte upload ring (%zu in use)",
                        size,
                        m_upload_ring.capacity(),
                        m_upload_ring.used());
            }
            return {};
        }
        upload_allocation allocation{};
        allocation.buffer_handle = m_upload_buffer;
        allocation.offset = *offset;
        allocation.size = size;
        allocation.data = m_upload_data + *offset;
        return allocation;
    }

    buffer d3d12_device::upload_buffer() const noexcept
    {
        return m_upload_buffer;
    }

    // -- Textures -----------------------------------------------------------

    texture d3d12_device::create_texture(const texture_descriptor& descriptor)
    {
        if (descriptor.width == 0 || descriptor.height == 0)
        {
            LOG_ERR("d3d12: create_texture with an extent of %ux%u", descriptor.width, descriptor.height);
            return {};
        }
        d3d12_texture record{};
        record.descriptor = descriptor;
        return texture{m_textures.insert(std::move(record))};
    }

    void d3d12_device::destroy(texture handle)
    {
        m_textures.remove(handle.id);
    }

    texture_memory_requirements d3d12_device::texture_memory(const texture_descriptor& descriptor)
    {
        texture_memory_requirements out{};
        const uint64_t bytes = texture_bytes(descriptor);
        out.alignment = texture_placement_alignment;
        out.size =
            (bytes + texture_placement_alignment - 1) / texture_placement_alignment * texture_placement_alignment;
        out.memory_type_bits = 1u;
        return out;
    }

    memory_heap d3d12_device::create_memory_heap(const memory_heap_descriptor& descriptor)
    {
        d3d12_memory_heap record{};
        record.size = descriptor.size;
        return memory_heap{m_memory_heaps.insert(record)};
    }

    void d3d12_device::destroy(memory_heap handle)
    {
        m_memory_heaps.remove(handle.id);
    }

    memory_usage d3d12_device::memory_stats() const
    {
        return memory_usage{};
    }

    void d3d12_device::write_texture(texture /*texture_handle*/, const void* /*data*/, size_t /*size*/) {}

    bool d3d12_device::write_texture_region(texture texture_handle,
                                            const texture_write_region& /*region*/,
                                            const void* /*data*/,
                                            size_t /*size*/)
    {
        return m_textures.lookup(texture_handle.id) != nullptr;
    }

    bool d3d12_device::read_texture(texture /*texture_handle*/,
                                    const texture_copy_region& /*region*/,
                                    void* /*out*/,
                                    size_t /*size*/)
    {
        return false;
    }

    void d3d12_device::write_texture_3d(texture /*texture_handle*/, const void* /*data*/, size_t /*size*/) {}

    void
    d3d12_device::write_cube_face(texture /*texture_handle*/, cube_face /*face*/, const void* /*data*/, size_t /*size*/)
    {
    }

    void d3d12_device::generate_mipmaps(texture /*texture_handle*/) {}

    // -- Samplers, shaders, layouts, pipelines, bind groups ------------------

    void d3d12_device::set_texture_anisotropy(float /*level*/) {}

    sampler d3d12_device::create_sampler(const sampler_descriptor& descriptor)
    {
        d3d12_sampler record{};
        record.descriptor = descriptor;
        return sampler{m_samplers.insert(record)};
    }

    void d3d12_device::destroy(sampler handle)
    {
        m_samplers.remove(handle.id);
    }

    shader_module d3d12_device::create_shader_module(const shader_module_descriptor& descriptor)
    {
        d3d12_shader_module record{};
        record.stage = descriptor.stage;
        return shader_module{m_shader_modules.insert(record)};
    }

    void d3d12_device::destroy(shader_module handle)
    {
        m_shader_modules.remove(handle.id);
    }

    bind_group_layout d3d12_device::create_bind_group_layout(const bind_group_layout_descriptor& descriptor)
    {
        d3d12_bind_group_layout record{};
        record.descriptor = descriptor;
        return bind_group_layout{m_bind_group_layouts.insert(std::move(record))};
    }

    void d3d12_device::destroy(bind_group_layout handle)
    {
        m_bind_group_layouts.remove(handle.id);
    }

    pipeline d3d12_device::create_pipeline(const pipeline_descriptor& /*descriptor*/)
    {
        d3d12_pipeline record{};
        record.compute = false;
        return pipeline{m_pipelines.insert(record)};
    }

    pipeline d3d12_device::create_compute_pipeline(const compute_pipeline_descriptor& /*descriptor*/)
    {
        d3d12_pipeline record{};
        record.compute = true;
        return pipeline{m_pipelines.insert(record)};
    }

    void d3d12_device::destroy(pipeline handle)
    {
        m_pipelines.remove(handle.id);
    }

    void d3d12_device::prewarm_attachment_formats(const attachment_formats& /*formats*/) {}

    void d3d12_device::set_pipeline_compile_jobs(core::job_pool* /*jobs*/) {}

    pipeline_compile_stats d3d12_device::compile_stats() const
    {
        return pipeline_compile_stats{};
    }

    bind_group d3d12_device::create_bind_group(const bind_group_descriptor& descriptor)
    {
        d3d12_bind_group record{};
        record.layout = descriptor.layout;
        return bind_group{m_bind_groups.insert(record)};
    }

    void d3d12_device::destroy(bind_group handle)
    {
        m_bind_groups.remove(handle.id);
    }

    // -- Queries ------------------------------------------------------------

    query_set d3d12_device::create_query_set(const query_set_descriptor& descriptor)
    {
        d3d12_query_set record{};
        record.count = descriptor.count;
        return query_set{m_query_sets.insert(record)};
    }

    void d3d12_device::destroy(query_set handle)
    {
        m_query_sets.remove(handle.id);
    }

    bool
    d3d12_device::resolve_queries(query_set /*set*/, uint32_t /*first*/, uint32_t /*count*/, uint64_t* /*out_ticks*/)
    {
        return false;
    }

    // -- Render targets -----------------------------------------------------

    render_target d3d12_device::create_render_target(const render_target_descriptor& descriptor)
    {
        if (const char* problem = validate_render_target_descriptor(descriptor))
        {
            LOG_ERR("d3d12: create_render_target: %s", problem);
            return {};
        }
        d3d12_render_target record{};
        record.width = descriptor.width;
        record.height = descriptor.height;
        record.sample_count = descriptor.sample_count;
        const auto allocate = [&](texture_format format, bool depth) -> texture
        {
            texture_descriptor texture_desc{};
            texture_desc.dimension = descriptor.dimension;
            texture_desc.format = format;
            texture_desc.width = descriptor.width;
            texture_desc.height = descriptor.height;
            texture_desc.array_layers = descriptor.array_layers;
            texture_desc.sample_count = descriptor.sample_count;
            texture_desc.usage =
                texture_usage_render_attachment | texture_usage_sampled | (depth ? 0u : texture_usage_copy_src);
            d3d12_texture texture_record{};
            texture_record.descriptor = texture_desc;
            texture_record.owned_by_render_target = true;
            return texture{m_textures.insert(texture_record)};
        };
        for (const attachment_desc& attachment : descriptor.color)
        {
            record.color.push_back(attachment.texture.valid() ? attachment.texture
                                                              : allocate(attachment.format, false));
        }
        if (descriptor.with_depth)
        {
            record.has_depth = true;
            record.depth =
                descriptor.depth.texture.valid() ? descriptor.depth.texture : allocate(descriptor.depth.format, true);
        }
        return render_target{m_render_targets.insert(std::move(record))};
    }

    void d3d12_device::destroy(render_target handle)
    {
        if (handle == m_swapchain_target)
        {
            return;
        }
        const d3d12_render_target* record = m_render_targets.lookup(handle.id);
        if (record == nullptr)
        {
            return;
        }
        const auto release = [&](texture attachment)
        {
            const d3d12_texture* texture_record = m_textures.lookup(attachment.id);
            if (texture_record != nullptr && texture_record->owned_by_render_target)
            {
                m_textures.remove(attachment.id);
            }
        };
        for (const texture attachment : record->color)
        {
            release(attachment);
        }
        if (record->has_depth)
        {
            release(record->depth);
        }
        m_render_targets.remove(handle.id);
    }

    texture d3d12_device::render_target_color_texture(render_target handle, uint32_t index)
    {
        const d3d12_render_target* record = m_render_targets.lookup(handle.id);
        if (record == nullptr || record->is_swapchain || index >= record->color.size())
        {
            return {};
        }
        return record->color[index];
    }

    texture d3d12_device::render_target_depth_texture(render_target handle)
    {
        const d3d12_render_target* record = m_render_targets.lookup(handle.id);
        if (record == nullptr || record->is_swapchain || !record->has_depth)
        {
            return {};
        }
        return record->depth;
    }
} // namespace rendering_engine::gpu::backend::d3d12
