// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/debug_draw/grid_pass.hpp>

#include <string>

#include <rendering_engine/gpu/bind_group.hpp>
#include <rendering_engine/gpu/buffer.hpp>
#include <rendering_engine/gpu/command_encoder.hpp>
#include <rendering_engine/gpu/device.hpp>
#include <rendering_engine/gpu/pipeline.hpp>
#include <rendering_engine/gpu/shader_hot_reload.hpp>
#include <rendering_engine/passes/post/fullscreen_triangle.hpp>
#include <rendering_engine/passes/view_bind_group.hpp>
#include <rendering_engine/view_resources.hpp>

namespace rendering_engine::debug_draw
{
    grid_pass::grid_pass(gpu::device& device, gpu::bind_group_layout frame_layout, float fade_distance)
        : m_device(&device)
    {
        auto& gpu = *m_device;

        m_vertex_shader = gpu::create_library_shader_module(gpu, "passes/fullscreen.hlsl", gpu::shader_stage::vertex);
        gpu::shader_variant fragment{"passes/editor_grid.hlsl"};
        fragment.defines.emplace_back("GRID_FADE_DISTANCE", std::to_string(fade_distance));
        m_fragment_shader = gpu::create_library_shader_module(gpu, fragment, gpu::shader_stage::fragment);

        gpu::buffer_descriptor vertex_descriptor{};
        vertex_descriptor.size = fullscreen_triangle_vertices.size() * sizeof(float);
        vertex_descriptor.usage = gpu::buffer_usage_vertex;
        vertex_descriptor.hint = gpu::buffer_usage_hint::static_data;
        vertex_descriptor.initial_data = fullscreen_triangle_vertices.data();
        m_vertex_buffer = gpu.create_buffer(vertex_descriptor);

        gpu::bind_group_layout_descriptor depth_layout{};
        depth_layout.entries.push_back({0, gpu::binding_kind::texture});
        m_depth_layout = gpu.create_bind_group_layout(depth_layout);

        gpu::vertex_buffer_layout vertex_layout{};
        vertex_layout.stride = sizeof(float) * 2;
        vertex_layout.attributes.push_back({0, 2, gpu::scalar_type::float32, 0});

        // The scene depth is sampled, not tested (see the header note).
        gpu::depth_state depth{};
        depth.test_enabled = false;
        depth.write_enabled = false;
        depth.compare = gpu::compare_function::always;

        gpu::rasterizer_state rasterizer{};
        rasterizer.cull = gpu::cull_mode::none;
        rasterizer.front = gpu::front_face::counter_clockwise;
        rasterizer.polygon = gpu::polygon_mode::fill;

        // Over the resolved scene colour by the grid's coverage, as the
        // grid material blends over the scene; the target's alpha stays as
        // the resolve wrote it.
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
        descriptor.bind_group_layouts.push_back(frame_layout);
        descriptor.bind_group_layouts.push_back(m_depth_layout);
        descriptor.attachments = {gpu::attachment_formats::single_color(view_scene_color_format)};
        m_pipeline = gpu.create_pipeline(descriptor);
    }

    grid_pass::~grid_pass()
    {
        auto& gpu = *m_device;
        if (m_pipeline.valid())
        {
            gpu.destroy(m_pipeline);
        }
        if (m_depth_layout.valid())
        {
            gpu.destroy(m_depth_layout);
        }
        if (m_vertex_buffer.valid())
        {
            gpu.destroy(m_vertex_buffer);
        }
        if (m_fragment_shader.valid())
        {
            gpu.destroy(m_fragment_shader);
        }
        if (m_vertex_shader.valid())
        {
            gpu.destroy(m_vertex_shader);
        }
    }

    void grid_pass::prepare(const frame_context& ctx)
    {
        const scene_view_data* view = ctx.resources->find(frame_resources::scene_view);
        const gpu::texture scene_depth = ctx.resources->get(frame_resources::scene_depth);
        m_draws = ctx.active_camera != nullptr && view != nullptr && scene_depth.valid();
        if (!m_draws)
        {
            return;
        }
        // The unjittered view: the resolved image this pass draws into is
        // the scene as the unjittered camera sees it.
        m_frame_group = view->frame_group;
        m_frame_offsets = view->overlay_frame_offsets;
        m_target = ctx.resources->get(frame_resources::scene_color).target;

        auto& depth_group = ctx.view_state<view_bind_group<1>>(this, *m_device);
        if (!depth_group.matches({scene_depth}))
        {
            auto& gpu = *m_device;
            gpu::binding_value depth_value{};
            depth_value.binding = 0;
            depth_value.kind = gpu::binding_kind::texture;
            depth_value.texture_value = scene_depth;
            gpu::bind_group_descriptor group{};
            group.layout = m_depth_layout;
            group.entries.push_back(depth_value);
            depth_group.reset(gpu.create_bind_group(group), {scene_depth});
        }
        m_depth_group = depth_group.group;
    }

    void grid_pass::record(gpu::command_encoder& encoder, const frame_context& ctx)
    {
        (void)ctx;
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
        pass_encoder->set_bind_group(0, m_frame_group, m_frame_offsets);
        pass_encoder->set_bind_group(1, m_depth_group);
        pass_encoder->set_vertex_buffer(0, m_vertex_buffer, 0, 0);
        pass_encoder->draw(3);
        pass_encoder->end();
    }
} // namespace rendering_engine::debug_draw
