// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/passes/post/distance_field_debug_pass.hpp>

#include <cstring>

#include <core/math/math.hpp>
#include <rendering_engine/gpu/bind_group.hpp>
#include <rendering_engine/gpu/buffer.hpp>
#include <rendering_engine/gpu/command_encoder.hpp>
#include <rendering_engine/gpu/device.hpp>
#include <rendering_engine/gpu/pipeline.hpp>
#include <rendering_engine/gpu/shader_hot_reload.hpp>
#include <rendering_engine/passes/post/fullscreen_triangle.hpp>
#include <rendering_engine/render_proxies.hpp>
#include <rendering_engine/view_resources.hpp>

namespace rendering_engine
{
    distance_field_debug_pass::distance_field_debug_pass(gpu::device& device) : m_device(&device)
    {
        auto& gpu = *m_device;
        m_vertex_shader = gpu::create_library_shader_module(gpu, "passes/fullscreen.hlsl", gpu::shader_stage::vertex);
        m_fragment_shader =
            gpu::create_library_shader_module(gpu, "passes/distance_field_debug.hlsl", gpu::shader_stage::fragment);

        gpu::buffer_descriptor vertex_descriptor{};
        vertex_descriptor.size = fullscreen_triangle_vertices.size() * sizeof(float);
        vertex_descriptor.usage = gpu::buffer_usage_vertex;
        vertex_descriptor.hint = gpu::buffer_usage_hint::static_data;
        vertex_descriptor.initial_data = fullscreen_triangle_vertices.data();
        m_vertex_buffer = gpu.create_buffer(vertex_descriptor);

        gpu::bind_group_layout_descriptor layout{};
        gpu::bind_group_layout_entry params{0, gpu::binding_kind::uniform_buffer};
        params.has_dynamic_offset = true;
        layout.entries.push_back(params);
        for (uint32_t level = 0; level < global_distance_field_levels; ++level)
        {
            gpu::bind_group_layout_entry texture{1 + level, gpu::binding_kind::texture};
            texture.dimension = gpu::texture_dimension::d3;
            texture.own_sampler = false;
            layout.entries.push_back(texture);
        }
        m_layout = gpu.create_bind_group_layout(layout);

        gpu::vertex_buffer_layout vertex_layout{};
        vertex_layout.stride = sizeof(float) * 2;
        vertex_layout.attributes.push_back({0, 2, gpu::scalar_type::float32, 0});
        gpu::depth_state depth{};
        depth.test_enabled = false;
        depth.write_enabled = false;
        depth.compare = gpu::compare_function::always;
        gpu::rasterizer_state rasterizer{};
        rasterizer.cull = gpu::cull_mode::none;
        rasterizer.front = gpu::front_face::counter_clockwise;
        rasterizer.polygon = gpu::polygon_mode::fill;
        gpu::blend_state blend{};
        blend.enabled = true;
        blend.src = gpu::blend_factor::src_alpha;
        blend.dst = gpu::blend_factor::one_minus_src_alpha;
        blend.op = gpu::blend_op::add;
        blend.write_mask = gpu::color_write_red | gpu::color_write_green | gpu::color_write_blue;
        gpu::pipeline_descriptor descriptor{};
        descriptor.vertex_shader = m_vertex_shader;
        descriptor.fragment_shader = m_fragment_shader;
        descriptor.vertex_buffers.push_back(vertex_layout);
        descriptor.depth = depth;
        descriptor.blend = blend;
        descriptor.rasterizer = rasterizer;
        descriptor.bind_group_layouts.push_back(m_layout);
        descriptor.attachments = {gpu::attachment_formats::single_color(view_ldr_color_format),
                                  gpu::attachment_formats::single_color(view_hdr_ldr_color_format)};
        m_pipeline = gpu.create_pipeline(descriptor);
    }

    distance_field_debug_pass::~distance_field_debug_pass()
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

    void distance_field_debug_pass::prepare(const frame_context& ctx)
    {
        const global_distance_field_data* field = ctx.resources->find(frame_resources::global_distance_field);
        m_draws = m_pipeline.valid() && ctx.active_camera != nullptr && field != nullptr && field->levels[0].valid();
        if (!m_draws)
        {
            return;
        }
        auto& gpu = *m_device;
        if (!m_group.valid() || m_bound_level != field->levels[0])
        {
            if (m_group.valid())
            {
                gpu.destroy(m_group);
            }
            gpu::bind_group_descriptor group{};
            group.layout = m_layout;
            gpu::binding_value params{};
            params.binding = 0;
            params.kind = gpu::binding_kind::uniform_buffer;
            params.buffer_value = gpu.upload_buffer();
            params.size = distance_field_debug_param_floats * sizeof(float);
            group.entries.push_back(params);
            for (uint32_t level = 0; level < global_distance_field_levels; ++level)
            {
                gpu::binding_value texture{};
                texture.binding = 1 + level;
                texture.kind = gpu::binding_kind::texture;
                texture.texture_value = field->levels[level];
                group.entries.push_back(texture);
            }
            m_group = gpu.create_bind_group(group);
            m_bound_level = field->levels[0];
        }
        m_draws = m_group.valid();

        // The camera's rays, through its unjittered projection.
        const camera_proxy& camera = *ctx.active_camera;
        std::array<float, distance_field_debug_param_floats> block{};
        const core::math::mat4 inverse = core::math::inverse(camera.projection * camera.view);
        std::memcpy(block.data(), inverse.m, sizeof(inverse.m));
        block[16] = camera.world.m[12];
        block[17] = camera.world.m[13];
        block[18] = camera.world.m[14];
        const auto params = pack_global_distance_field_params(*field);
        std::memcpy(block.data() + 20, params.data(), sizeof(params));
        m_offset = gpu::upload(gpu, block.data(), sizeof(block)).dynamic_offset();
        m_target = ctx.resources->get(frame_resources::ldr_color).target;
    }

    void distance_field_debug_pass::record(gpu::command_encoder& encoder, const frame_context& /*ctx*/)
    {
        if (!m_draws)
        {
            return;
        }
        gpu::render_pass_descriptor descriptor{};
        descriptor.target = m_target;
        descriptor.color[0].load = gpu::load_op::load;
        descriptor.use_depth = false;
        auto pass_encoder = encoder.begin_render_pass(descriptor);
        pass_encoder->set_pipeline(m_pipeline);
        pass_encoder->set_bind_group(0, m_group, {&m_offset, 1});
        pass_encoder->set_vertex_buffer(0, m_vertex_buffer, 0, 0);
        pass_encoder->draw(3);
        pass_encoder->end();
    }
} // namespace rendering_engine
