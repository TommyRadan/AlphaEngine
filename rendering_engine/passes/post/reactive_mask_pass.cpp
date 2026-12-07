// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/passes/post/reactive_mask_pass.hpp>

#include <cstddef>

#include <assets/vertex.hpp>
#include <core/math/frustum.hpp>
#include <core/math/math.hpp>
#include <rendering_engine/gpu/bind_group.hpp>
#include <rendering_engine/gpu/buffer.hpp>
#include <rendering_engine/gpu/device.hpp>
#include <rendering_engine/gpu/pipeline.hpp>
#include <rendering_engine/gpu/render_target.hpp>
#include <rendering_engine/gpu/shader.hpp>
#include <rendering_engine/gpu/shader_hot_reload.hpp>
#include <rendering_engine/materials/material.hpp>
#include <rendering_engine/materials/material_template.hpp>
#include <rendering_engine/materials/pipeline_variant.hpp>
#include <rendering_engine/mesh_draws.hpp>
#include <rendering_engine/passes/motion_vectors.hpp>
#include <rendering_engine/passes/projection_jitter.hpp>
#include <rendering_engine/passes/view_bind_group.hpp>
#include <rendering_engine/renderables/draw_data.hpp>

namespace
{
    // std140 layout of the ReactiveDraw block (shaders/passes/
    // reactive_mask.hlsl): the jittered view-projection, the inverse
    // projection, and the depth slack with the draw's reactive value.
    struct reactive_draw_block
    {
        core::math::mat4 jittered_view_projection;
        core::math::mat4 inverse_projection;
        core::math::vec4 params;
    };
    static_assert(sizeof(reactive_draw_block) == 144, "the ReactiveDraw block is two mat4s and a vec4");
    constexpr size_t block_size = sizeof(reactive_draw_block);

    // Vertex attribute locations, shared with shaders/passes/
    // reactive_mask.hlsl and the standard material's skinning variant.
    constexpr uint32_t position_location = 0;
    constexpr uint32_t joints_location = 4;
    constexpr uint32_t weights_location = 5;

    // The slot the pipelines read the draw-data group at.
    constexpr uint32_t draw_slot = 1;

    // The reactive value @p draw is drawn into the mask with, or 0 when it
    // is not drawn: a drawn, non-instanced draw with a draw record, through
    // a reactive material of triangles or lines, or of points that write
    // their depth (a point is marked where the scene depth holds it).
    float reactive_value(const rendering_engine::mesh_draw& draw)
    {
        if (!draw.drawable)
        {
            return 0.0f;
        }
        const rendering_engine::draw_item& item = draw.item;
        if (item.mat == nullptr || item.instance_buffer.valid() || item.indirect_buffer.valid() ||
            item.draw_index == rendering_engine::no_draw_index || !item.per_draw_bind_group.valid())
        {
            return 0.0f;
        }
        const float reactive = item.mat->reactive();
        if (reactive <= 0.0f)
        {
            return 0.0f;
        }
        const rendering_engine::material_params& params = item.mat->params();
        using rendering_engine::gpu::primitive_topology;
        const primitive_topology topology = item.mat->get_template().descriptor().topology;
        if (topology == primitive_topology::triangles)
        {
            return reactive;
        }
        if (item.mat->is_skinned())
        {
            return 0.0f;
        }
        if (topology == primitive_topology::lines)
        {
            return reactive;
        }
        if (topology == primitive_topology::points && !params.transparent && params.depth_test && params.depth_write)
        {
            return reactive;
        }
        return 0.0f;
    }
} // namespace

namespace rendering_engine
{
    reactive_mask_pass::reactive_mask_pass(gpu::device& device, uint32_t width, uint32_t height) : m_device(&device)
    {
        // Degenerate backbuffer: leave the pass disabled.
        if (width == 0 || height == 0)
        {
            return;
        }
        auto& gpu = *m_device;

        gpu::bind_group_layout_descriptor layout{};
        layout.entries.push_back({0, gpu::binding_kind::texture});
        // Each draw's block is uploaded every frame and bound by offset.
        gpu::bind_group_layout_entry block_entry{1, gpu::binding_kind::uniform_buffer};
        block_entry.has_dynamic_offset = true;
        layout.entries.push_back(block_entry);
        m_layout = gpu.create_bind_group_layout(layout);
        m_draw_layout = gpu.create_bind_group_layout(draw_data_layout_descriptor());

        const gpu::shader_variant points{"passes/reactive_mask.hlsl", {{"POINTS", "1"}}};
        m_vertex_shader =
            gpu::create_library_shader_module(gpu, "passes/reactive_mask.hlsl", gpu::shader_stage::vertex);
        m_skinned_vertex_shader = gpu::create_library_shader_module(
            gpu, gpu::shader_variant{"passes/reactive_mask.hlsl", {{"SKINNED", "1"}}}, gpu::shader_stage::vertex);
        m_point_vertex_shader = gpu::create_library_shader_module(gpu, points, gpu::shader_stage::vertex);
        m_fragment_shader =
            gpu::create_library_shader_module(gpu, "passes/reactive_mask.hlsl", gpu::shader_stage::fragment);
        m_point_fragment_shader = gpu::create_library_shader_module(gpu, points, gpu::shader_stage::fragment);

        m_pipeline = create_pipeline(m_vertex_shader, m_fragment_shader, false, gpu::primitive_topology::triangles);
        m_skinned_pipeline =
            create_pipeline(m_skinned_vertex_shader, m_fragment_shader, true, gpu::primitive_topology::triangles);
        m_line_pipeline = create_pipeline(m_vertex_shader, m_fragment_shader, false, gpu::primitive_topology::lines);
        m_point_pipeline =
            create_pipeline(m_point_vertex_shader, m_point_fragment_shader, false, gpu::primitive_topology::points);
        m_enabled = true;
    }

    reactive_mask_pass::~reactive_mask_pass()
    {
        auto& gpu = *m_device;
        for (gpu::pipeline* pipeline : {&m_pipeline, &m_skinned_pipeline, &m_line_pipeline, &m_point_pipeline})
        {
            if (pipeline->valid())
            {
                gpu.destroy(*pipeline);
                *pipeline = {};
            }
        }
        for (gpu::shader_module* module : {&m_vertex_shader,
                                           &m_skinned_vertex_shader,
                                           &m_point_vertex_shader,
                                           &m_fragment_shader,
                                           &m_point_fragment_shader})
        {
            if (module->valid())
            {
                gpu.destroy(*module);
                *module = {};
            }
        }
        for (gpu::bind_group_layout* layout : {&m_layout, &m_draw_layout})
        {
            if (layout->valid())
            {
                gpu.destroy(*layout);
                *layout = {};
            }
        }
    }

    gpu::pipeline reactive_mask_pass::create_pipeline(gpu::shader_module vertex_shader,
                                                      gpu::shader_module fragment_shader,
                                                      bool skinned,
                                                      gpu::primitive_topology topology)
    {
        // The leading position of every mesh record, with the stride each
        // draw supplies; a skinned draw's record also carries its joint
        // indices and weights.
        gpu::vertex_buffer_layout vertex_layout{};
        vertex_layout.stride = 0;
        vertex_layout.attributes.push_back({position_location, 3, gpu::scalar_type::float32, 0});
        if (skinned)
        {
            using skin_vertex = assets::vertex_position_uv_normal_tangent_skin;
            gpu::vertex_attribute joints_attribute{
                joints_location, 4, gpu::scalar_type::uint16, static_cast<uint32_t>(offsetof(skin_vertex, joints))};
            joints_attribute.normalized = false;
            vertex_layout.attributes.push_back(joints_attribute);
            vertex_layout.attributes.push_back({weights_location,
                                                4,
                                                gpu::scalar_type::float32,
                                                static_cast<uint32_t>(offsetof(skin_vertex, weights))});
        }

        // No depth attachment: the fragment stage compares with the scene
        // depth itself. Both faces rasterise.
        gpu::depth_state depth{};
        depth.test_enabled = false;
        depth.write_enabled = false;
        depth.compare = gpu::compare_function::always;

        // Overlapping reactive draws keep the largest value, as FidelityFX's
        // own mask generation does.
        gpu::blend_state blend{};
        blend.enabled = true;
        blend.src = gpu::blend_factor::one;
        blend.dst = gpu::blend_factor::one;
        blend.op = gpu::blend_op::max;

        gpu::rasterizer_state rasterizer{};
        rasterizer.cull = gpu::cull_mode::none;
        rasterizer.front = gpu::front_face::counter_clockwise;
        rasterizer.polygon = gpu::polygon_mode::fill;

        gpu::pipeline_descriptor descriptor{};
        descriptor.vertex_shader = vertex_shader;
        descriptor.fragment_shader = fragment_shader;
        descriptor.topology = topology;
        descriptor.vertex_buffers.push_back(vertex_layout);
        descriptor.depth = depth;
        descriptor.blend = blend;
        descriptor.rasterizer = rasterizer;
        descriptor.bind_group_layouts.push_back(m_layout);
        descriptor.bind_group_layouts.push_back(m_draw_layout);
        descriptor.push_constant_ranges.push_back(per_draw_push_constant_range());
        descriptor.attachments = {gpu::attachment_formats::single_color(gpu::texture_format::r8_unorm)};
        return m_device->create_pipeline(descriptor);
    }

    gpu::pipeline reactive_mask_pass::pipeline_for(const draw_item& item) const
    {
        switch (item.mat->get_template().descriptor().topology)
        {
        case gpu::primitive_topology::lines:
            return m_line_pipeline;
        case gpu::primitive_topology::points:
            return m_point_pipeline;
        default:
            return item.mat->is_skinned() ? m_skinned_pipeline : m_pipeline;
        }
    }

    gpu::bind_group reactive_mask_pass::build_bind_group(gpu::texture scene_depth)
    {
        auto& gpu = *m_device;

        gpu::bind_group_descriptor descriptor{};
        descriptor.layout = m_layout;

        gpu::binding_value depth_slot{};
        depth_slot.binding = 0;
        depth_slot.kind = gpu::binding_kind::texture;
        depth_slot.texture_value = scene_depth;
        descriptor.entries.push_back(depth_slot);

        gpu::binding_value block_slot{};
        block_slot.binding = 1;
        block_slot.kind = gpu::binding_kind::uniform_buffer;
        block_slot.buffer_value = gpu.upload_buffer();
        block_slot.size = block_size;
        descriptor.entries.push_back(block_slot);

        return gpu.create_bind_group(descriptor);
    }

    void reactive_mask_pass::prepare(const frame_context& ctx)
    {
        m_clear = false;
        m_draws.clear();
        if (!m_enabled)
        {
            return;
        }

        transient_target& mask = ctx.view_state<view_transient>(this, *m_device).target;
        mask.follow(*m_device, *ctx.transients, frame_resources::reactive_mask.name);
        m_target = mask.target();
        if (!m_target.valid())
        {
            return;
        }
        ctx.resources->publish(frame_resources::reactive_mask, mask.texture());
        m_clear = true;

        const gpu::texture scene_depth = ctx.resources->get(frame_resources::scene_depth);
        if (ctx.active_camera == nullptr || !scene_depth.valid())
        {
            return;
        }

        // The draws the camera sees, as the scene pass culls them: by layer,
        // then by the unjittered frustum.
        const uint32_t camera_mask = ctx.active_camera->culling_mask;
        const core::math::frustum& view_frustum = ctx.active_camera->frustum;
        reactive_draw_block block{};
        block.jittered_view_projection =
            jitter_projection(ctx.active_camera->projection, ctx.jitter) * ctx.active_camera->view;
        block.inverse_projection = core::math::inverse(ctx.active_camera->projection);
        for (const mesh_draw& draw : ctx.scene_draws)
        {
            if ((draw.layer_mask & camera_mask) == 0)
            {
                continue;
            }
            const float value = reactive_value(draw);
            if (value <= 0.0f || (draw.bounded && !view_frustum.intersects(draw.bounds)))
            {
                continue;
            }
            block.params = core::math::vec4{object_velocity_depth_tolerance, object_velocity_depth_bias, value, 0.0f};
            m_draws.push_back({draw.item, gpu::upload(*m_device, &block, block_size).dynamic_offset()});
        }
        if (m_draws.empty())
        {
            return;
        }

        auto& input = ctx.view_state<view_bind_group<1>>(this, *m_device);
        if (!input.matches({scene_depth}))
        {
            input.reset(build_bind_group(scene_depth), {scene_depth});
        }
        m_bind_group = input.group;
    }

    void reactive_mask_pass::record(gpu::command_encoder& encoder, const frame_context& /*ctx*/)
    {
        if (!m_clear)
        {
            return;
        }

        gpu::render_pass_descriptor descriptor{};
        descriptor.target = m_target;
        descriptor.color[0].load = gpu::load_op::clear;
        descriptor.color[0].clear_color = {0.0f, 0.0f, 0.0f, 0.0f};
        descriptor.use_depth = false;

        auto pass_encoder = encoder.begin_render_pass(descriptor);
        gpu::pipeline bound_pipeline{};
        gpu::bind_group bound_draw_group{};
        for (const reactive_draw& draw : m_draws)
        {
            const draw_item& item = draw.item;
            const gpu::pipeline pipeline = pipeline_for(item);
            if (!pipeline.valid())
            {
                continue;
            }
            if (pipeline != bound_pipeline)
            {
                pass_encoder->set_pipeline(pipeline);
                bound_pipeline = pipeline;
                bound_draw_group = {};
            }
            pass_encoder->set_bind_group(0, m_bind_group, {&draw.block_offset, 1});
            bind_per_draw(*pass_encoder, item, draw_slot, bound_draw_group);
            pass_encoder->set_vertex_buffer(0, item.vertex_buffer, 0, item.vertex_stride);
            if (item.index_buffer.valid())
            {
                pass_encoder->set_index_buffer(item.index_buffer, item.index_format);
                pass_encoder->draw_indexed(item.index_count, item.instance_count, item.first_index, item.vertex_offset);
            }
            else
            {
                pass_encoder->draw(item.vertex_count, item.instance_count, static_cast<uint32_t>(item.vertex_offset));
            }
        }
        pass_encoder->end();
    }
} // namespace rendering_engine
