// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <tests/support/null_device.hpp>

#include <algorithm>
#include <cstring>
#include <span>
#include <utility>

namespace tests
{
    namespace gpu = rendering_engine::gpu;

    namespace
    {
        // The alignment the null device gives an upload slice, the strictest a backend asks for.
        constexpr std::size_t upload_alignment = 256;
    } // namespace

    null_device::null_device()
    {
        m_limits.max_texture_size_2d = 16384;
        m_limits.max_texture_size_3d = 2048;
        m_limits.max_texture_size_cube = 16384;
        m_limits.max_array_layers = 2048;
        m_limits.max_color_attachments = 8;
        m_limits.uniform_buffer_offset_alignment = static_cast<uint32_t>(upload_alignment);
        m_limits.storage_buffer_offset_alignment = static_cast<uint32_t>(upload_alignment);
        m_limits.max_push_constants_size = gpu::min_push_constants_size;

        m_upload_buffer.id = next_id();
        m_buffers[m_upload_buffer.id].resize(gpu::upload_buffer_size);
    }

    null_device::~null_device() = default;

    const gpu::pipeline_descriptor* null_device::find_pipeline(gpu::pipeline handle) const
    {
        const auto it = m_pipelines.find(handle.id);
        return it != m_pipelines.end() ? &it->second : nullptr;
    }

    const gpu::bind_group_layout_descriptor* null_device::find_layout(gpu::bind_group_layout handle) const
    {
        const auto it = m_layouts.find(handle.id);
        return it != m_layouts.end() ? &it->second : nullptr;
    }

    void null_device::init(const gpu::surface_desc& /*surface*/, uint32_t /*frames_in_flight*/) {}

    void null_device::quit() {}

    gpu::texture_usage null_device::format_support(gpu::texture_format /*format*/) const
    {
        return gpu::texture_usage_default | gpu::texture_usage_render_attachment | gpu::texture_usage_storage;
    }

    gpu::buffer null_device::create_buffer(const gpu::buffer_descriptor& descriptor)
    {
        gpu::buffer handle{next_id()};
        std::vector<std::byte>& bytes = m_buffers[handle.id];
        bytes.resize(descriptor.size);
        if (descriptor.initial_data != nullptr && descriptor.size > 0)
        {
            std::memcpy(bytes.data(), descriptor.initial_data, descriptor.size);
        }
        return handle;
    }

    gpu::texture null_device::create_texture(const gpu::texture_descriptor& /*descriptor*/)
    {
        return gpu::texture{next_id()};
    }

    gpu::texture_memory_requirements null_device::texture_memory(const gpu::texture_descriptor& /*descriptor*/)
    {
        return {};
    }

    gpu::memory_heap null_device::create_memory_heap(const gpu::memory_heap_descriptor& /*descriptor*/)
    {
        return gpu::memory_heap{next_id()};
    }

    gpu::memory_usage null_device::memory_stats() const
    {
        return {};
    }

    void null_device::set_texture_anisotropy(float /*level*/) {}

    gpu::sampler null_device::create_sampler(const gpu::sampler_descriptor& /*descriptor*/)
    {
        return gpu::sampler{next_id()};
    }

    gpu::shader_module null_device::create_shader_module(const gpu::shader_module_descriptor& descriptor)
    {
        gpu::shader_module handle{next_id()};
        m_modules[handle.id] = module_record{descriptor.stage, gpu::reflect_spirv(descriptor.code)};
        return handle;
    }

    gpu::bind_group_layout null_device::create_bind_group_layout(const gpu::bind_group_layout_descriptor& descriptor)
    {
        gpu::bind_group_layout handle{next_id()};
        m_layouts[handle.id] = descriptor;
        return handle;
    }

    std::string null_device::binding_mismatches(const std::vector<gpu::bind_group_layout>& layouts,
                                                const std::vector<gpu::shader_module>& stages,
                                                const std::vector<gpu::push_constant_range>& ranges) const
    {
        std::vector<const gpu::bind_group_layout_descriptor*> groups;
        groups.reserve(layouts.size());
        for (const gpu::bind_group_layout layout : layouts)
        {
            groups.push_back(find_layout(layout));
        }
        std::string problems;
        for (const gpu::shader_module module : stages)
        {
            const auto it = m_modules.find(module.id);
            if (it == m_modules.end() || !it->second.reflection.has_value())
            {
                continue;
            }
            const gpu::shader_stages bit = gpu::shader_stage_bit(it->second.stage);
            uint32_t push_constant_bytes = 0;
            for (const gpu::push_constant_range& range : ranges)
            {
                if ((range.stages & bit) != 0u)
                {
                    push_constant_bytes = std::max(push_constant_bytes, range.offset + range.size);
                }
            }
            const gpu::reflected_stage stage{it->second.stage, &*it->second.reflection};
            problems += gpu::check_pipeline_bindings(
                std::span<const gpu::reflected_stage>{&stage, 1}, groups, push_constant_bytes);
        }
        return problems;
    }

    gpu::pipeline null_device::create_pipeline(const gpu::pipeline_descriptor& descriptor)
    {
        const std::vector<gpu::shader_module> stages{descriptor.vertex_shader,
                                                     descriptor.fragment_shader,
                                                     descriptor.geometry_shader,
                                                     descriptor.tessellation_control_shader,
                                                     descriptor.tessellation_evaluation_shader};
        if (std::string problems =
                binding_mismatches(descriptor.bind_group_layouts, stages, descriptor.push_constant_ranges);
            !problems.empty())
        {
            m_pipeline_errors.push_back(std::move(problems));
            return {};
        }
        gpu::pipeline handle{next_id()};
        m_pipelines[handle.id] = descriptor;
        return handle;
    }

    gpu::pipeline null_device::create_compute_pipeline(const gpu::compute_pipeline_descriptor& descriptor)
    {
        const std::vector<gpu::shader_module> stages{descriptor.compute_shader};
        if (std::string problems = binding_mismatches(descriptor.bind_group_layouts, stages, {}); !problems.empty())
        {
            m_pipeline_errors.push_back(std::move(problems));
            return {};
        }
        return gpu::pipeline{next_id()};
    }

    void null_device::prewarm_attachment_formats(const gpu::attachment_formats& /*formats*/) {}

    void null_device::set_pipeline_compile_jobs(core::job_pool* /*jobs*/) {}

    gpu::pipeline_compile_stats null_device::compile_stats() const
    {
        return {};
    }

    gpu::bind_group null_device::create_bind_group(const gpu::bind_group_descriptor& /*descriptor*/)
    {
        return gpu::bind_group{next_id()};
    }

    gpu::query_set null_device::create_query_set(const gpu::query_set_descriptor& /*descriptor*/)
    {
        return gpu::query_set{next_id()};
    }

    void null_device::destroy(gpu::buffer handle)
    {
        if (handle != m_upload_buffer)
        {
            m_buffers.erase(handle.id);
        }
    }

    void null_device::destroy(gpu::texture /*handle*/) {}

    void null_device::destroy(gpu::sampler /*handle*/) {}

    void null_device::destroy(gpu::shader_module handle)
    {
        m_modules.erase(handle.id);
    }

    void null_device::destroy(gpu::bind_group_layout handle)
    {
        m_layouts.erase(handle.id);
    }

    void null_device::destroy(gpu::pipeline handle)
    {
        m_pipelines.erase(handle.id);
    }

    void null_device::destroy(gpu::bind_group /*handle*/) {}

    void null_device::destroy(gpu::query_set /*handle*/) {}

    void null_device::destroy(gpu::memory_heap /*handle*/) {}

    void null_device::write_buffer(gpu::buffer buffer_handle, const void* data, size_t size, size_t offset)
    {
        const auto it = m_buffers.find(buffer_handle.id);
        if (it == m_buffers.end() || data == nullptr || offset + size > it->second.size())
        {
            return;
        }
        std::memcpy(it->second.data() + offset, data, size);
    }

    bool null_device::read_buffer(gpu::buffer buffer_handle, void* out, size_t size, size_t offset)
    {
        const auto it = m_buffers.find(buffer_handle.id);
        if (it == m_buffers.end() || out == nullptr || offset + size > it->second.size())
        {
            return false;
        }
        std::memcpy(out, it->second.data() + offset, size);
        return true;
    }

    gpu::upload_allocation null_device::allocate_upload(size_t size)
    {
        std::vector<std::byte>& bytes = m_buffers[m_upload_buffer.id];
        const std::size_t offset = (m_upload_cursor + upload_alignment - 1) / upload_alignment * upload_alignment;
        if (size == 0 || offset + size > bytes.size())
        {
            return {};
        }
        m_upload_cursor = offset + size;
        return gpu::upload_allocation{m_upload_buffer, offset, size, bytes.data() + offset};
    }

    gpu::buffer null_device::upload_buffer() const noexcept
    {
        return m_upload_buffer;
    }

    void null_device::write_texture(gpu::texture /*texture_handle*/, const void* /*data*/, size_t /*size*/) {}

    bool null_device::write_texture_region(gpu::texture /*texture_handle*/,
                                           const gpu::texture_write_region& /*region*/,
                                           const void* /*data*/,
                                           size_t /*size*/)
    {
        return true;
    }

    bool null_device::read_texture(gpu::texture /*texture_handle*/,
                                   const gpu::texture_copy_region& /*region*/,
                                   void* /*out*/,
                                   size_t /*size*/)
    {
        return false;
    }

    void null_device::write_texture_3d(gpu::texture /*texture_handle*/, const void* /*data*/, size_t /*size*/) {}

    void null_device::write_cube_face(gpu::texture /*texture_handle*/,
                                      gpu::cube_face /*face*/,
                                      const void* /*data*/,
                                      size_t /*size*/)
    {
    }

    void null_device::generate_mipmaps(gpu::texture /*texture_handle*/) {}

    gpu::render_target null_device::swapchain_target()
    {
        return {};
    }

    void null_device::resize_swapchain(uint32_t /*width*/, uint32_t /*height*/) {}

    bool null_device::swapchain_suspended() const
    {
        return true;
    }

    bool null_device::swapchain_encodes_srgb() const
    {
        return false;
    }

    gpu::render_target null_device::create_render_target(const gpu::render_target_descriptor& /*descriptor*/)
    {
        return gpu::render_target{next_id()};
    }

    void null_device::destroy(gpu::render_target /*handle*/) {}

    gpu::texture null_device::render_target_color_texture(gpu::render_target /*handle*/, uint32_t /*index*/)
    {
        return {};
    }

    gpu::texture null_device::render_target_depth_texture(gpu::render_target /*handle*/)
    {
        return {};
    }

    bool null_device::resolve_queries(gpu::query_set /*set*/,
                                      uint32_t /*first*/,
                                      uint32_t /*count*/,
                                      uint64_t* /*out_ticks*/)
    {
        return false;
    }

    uint32_t null_device::frames_in_flight() const noexcept
    {
        return 1;
    }

    uint32_t null_device::frame_slot() const noexcept
    {
        return 0;
    }

    void null_device::begin_frame()
    {
        m_upload_cursor = 0;
    }

    void null_device::end_frame() {}

    std::unique_ptr<gpu::command_encoder> null_device::create_command_encoder()
    {
        return nullptr;
    }

    void null_device::submit(std::unique_ptr<gpu::command_encoder> /*encoder*/) {}
} // namespace tests
