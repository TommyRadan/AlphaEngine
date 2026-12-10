// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/passes/post/surface_cache_debug_pass.hpp>

#include <algorithm>

#include <rendering_engine/gpu/bind_group.hpp>
#include <rendering_engine/gpu/buffer.hpp>
#include <rendering_engine/gpu/command_encoder.hpp>
#include <rendering_engine/gpu/device.hpp>
#include <rendering_engine/gpu/pipeline.hpp>
#include <rendering_engine/gpu/shader_hot_reload.hpp>
#include <rendering_engine/lighting/surface_cache.hpp>
#include <rendering_engine/passes/post/fullscreen_triangle.hpp>
#include <rendering_engine/view_resources.hpp>

namespace rendering_engine
{
    surface_cache_debug_pass::surface_cache_debug_pass(gpu::device& device) : m_device(&device)
    {
        auto& gpu = *m_device;
        m_vertex_shader = gpu::create_library_shader_module(gpu, "passes/fullscreen.hlsl", gpu::shader_stage::vertex);
        m_fragment_shader =
            gpu::create_library_shader_module(gpu, "passes/surface_cache_debug.hlsl", gpu::shader_stage::fragment);

        gpu::buffer_descriptor vertex_descriptor{};
        vertex_descriptor.size = fullscreen_triangle_vertices.size() * sizeof(float);
        vertex_descriptor.usage = gpu::buffer_usage_vertex;
        vertex_descriptor.hint = gpu::buffer_usage_hint::static_data;
        vertex_descriptor.initial_data = fullscreen_triangle_vertices.data();
        m_vertex_buffer = gpu.create_buffer(vertex_descriptor);

        gpu::bind_group_layout_descriptor layout{};
        gpu::bind_group_layout_entry texture{0, gpu::binding_kind::texture};
        texture.own_sampler = false;
        layout.entries.push_back(texture);
        m_layout = gpu.create_bind_group_layout(layout);

        gpu::vertex_buffer_layout vertex_layout{};
        vertex_layout.stride = sizeof(float) * 2;
        vertex_layout.attributes.push_back({0, 2, gpu::scalar_type::float32, 0});
        gpu::pipeline_descriptor descriptor{};
        descriptor.vertex_shader = m_vertex_shader;
        descriptor.fragment_shader = m_fragment_shader;
        descriptor.vertex_buffers.push_back(vertex_layout);
        descriptor.depth.test_enabled = false;
        descriptor.depth.write_enabled = false;
        descriptor.depth.compare = gpu::compare_function::always;
        descriptor.rasterizer.cull = gpu::cull_mode::none;
        descriptor.bind_group_layouts.push_back(m_layout);
        descriptor.attachments = {gpu::attachment_formats::single_color(view_ldr_color_format),
                                  gpu::attachment_formats::single_color(view_hdr_ldr_color_format)};
        m_pipeline = gpu.create_pipeline(descriptor);
    }

    surface_cache_debug_pass::~surface_cache_debug_pass()
    {
        auto& gpu = *m_device;
        if (m_group.valid())
        {
            gpu.destroy(m_group);
        }
        if (m_pipeline.valid())
        {
            gpu.destroy(m_pipeline);
        }
        if (m_layout.valid())
        {
            gpu.destroy(m_layout);
        }
        if (m_vertex_buffer.valid())
        {
            gpu.destroy(m_vertex_buffer);
        }
        for (gpu::shader_module shader : {m_fragment_shader, m_vertex_shader})
        {
            if (shader.valid())
            {
                gpu.destroy(shader);
            }
        }
    }

    void surface_cache_debug_pass::prepare(const frame_context& ctx)
    {
        const surface_cache_data* data = ctx.resources->find(frame_resources::surface_cache);
        const gpu::texture radiance =
            data != nullptr && data->cache != nullptr ? data->cache->radiance_texture() : gpu::texture{};
        m_draws = m_pipeline.valid() && radiance.valid() && ctx.output_width > 0 && ctx.output_height > 0;
        if (!m_draws)
        {
            return;
        }
        auto& gpu = *m_device;
        if (!m_group.valid() || m_bound != radiance)
        {
            if (m_group.valid())
            {
                gpu.destroy(m_group);
            }
            gpu::bind_group_descriptor group{};
            group.layout = m_layout;
            gpu::binding_value texture{};
            texture.binding = 0;
            texture.kind = gpu::binding_kind::texture;
            texture.texture_value = radiance;
            group.entries.push_back(texture);
            m_group = gpu.create_bind_group(group);
            m_bound = radiance;
        }
        m_draws = m_group.valid();
        m_size = static_cast<int>(std::min(ctx.output_width, ctx.output_height) / 2);
        m_target = ctx.resources->get(frame_resources::ldr_color).target;
    }

    void surface_cache_debug_pass::record(gpu::command_encoder& encoder, const frame_context& /*ctx*/)
    {
        if (!m_draws || m_size <= 0)
        {
            return;
        }
        gpu::render_pass_descriptor descriptor{};
        descriptor.target = m_target;
        descriptor.color[0].load = gpu::load_op::load;
        descriptor.use_depth = false;
        auto pass_encoder = encoder.begin_render_pass(descriptor);
        pass_encoder->set_viewport(0, 0, m_size, m_size);
        pass_encoder->set_scissor(0, 0, m_size, m_size);
        pass_encoder->set_pipeline(m_pipeline);
        pass_encoder->set_bind_group(0, m_group);
        pass_encoder->set_vertex_buffer(0, m_vertex_buffer, 0, 0);
        pass_encoder->draw(3);
        pass_encoder->end();
    }
} // namespace rendering_engine
