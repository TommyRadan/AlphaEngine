// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/passes/post/velocity_pass.hpp>

#include <cstddef>
#include <string>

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
#include <rendering_engine/passes/post/fullscreen_triangle.hpp>
#include <rendering_engine/passes/projection_jitter.hpp>
#include <rendering_engine/passes/view_bind_group.hpp>
#include <rendering_engine/renderables/draw_data.hpp>

namespace
{
    // The reprojection is shaders/passes/velocity.hlsl, drawn over the
    // shared fullscreen triangle: each pixel's previous-frame UV is
    // reconstructed from the scene depth through the baked
    // prevViewProj * inverse(curViewProj) matrix, after the frame's
    // temporal-AA jitter is subtracted from its NDC position, and the
    // motion vector is the UV delta the TAA resolve reads history at. The
    // depth helpers it includes live in shaders/include/depth_utils.hlsli.

    // std140 layout of the Reprojection block (shaders/include/
    // reprojection.hlsli): the camera reprojection, the jitter, the
    // jittered, current and previous view-projections, the inverse
    // projection and the object depth slack.
    struct reprojection_block
    {
        core::math::mat4 reprojection;
        core::math::vec4 jitter;
        core::math::mat4 jittered_view_projection;
        core::math::mat4 view_projection;
        core::math::mat4 previous_view_projection;
        core::math::mat4 inverse_projection;
        core::math::vec4 depth_tolerance;
    };
    static_assert(sizeof(reprojection_block) == 352, "the Reprojection block is five mat4s and two vec4s");
    constexpr size_t reproj_ubo_size = sizeof(reprojection_block);

    // Vertex attribute locations of the object pipelines, shared with
    // shaders/passes/object_velocity.hlsl and the standard material's
    // skinning variant.
    constexpr uint32_t position_location = 0;
    constexpr uint32_t joints_location = 4;
    constexpr uint32_t weights_location = 5;

    // The slot the object pipelines read the draw-data group at.
    constexpr uint32_t draw_slot = 1;

    // Whether @p draw is one the object pipelines write motion for: drawn
    // and moved, not instanced, through an opaque, depth-tested,
    // depth-writing material (what the scene depth holds) of triangles,
    // lines or points.
    bool writes_object_motion(const rendering_engine::mesh_draw& draw)
    {
        if (!draw.drawable || !draw.moved)
        {
            return false;
        }
        const rendering_engine::draw_item& item = draw.item;
        if (item.mat == nullptr || item.instance_buffer.valid() || item.indirect_buffer.valid() ||
            item.draw_index == rendering_engine::no_draw_index || !item.per_draw_bind_group.valid())
        {
            return false;
        }
        const rendering_engine::material_params& params = item.mat->params();
        if (params.transparent || !params.depth_test || !params.depth_write)
        {
            return false;
        }
        using rendering_engine::gpu::primitive_topology;
        const primitive_topology topology = item.mat->get_template().descriptor().topology;
        if (topology == primitive_topology::triangles)
        {
            return true;
        }
        return (topology == primitive_topology::lines || topology == primitive_topology::points) &&
               !item.mat->is_skinned();
    }
} // namespace

namespace rendering_engine
{
    velocity_pass::velocity_pass(gpu::device& device, uint32_t width, uint32_t height) : m_device(&device)
    {
        auto& gpu = *m_device;

        // Degenerate backbuffer (no settings, zero-sized window): leave the
        // pass disabled so it publishes no motion vectors.
        if (width == 0 || height == 0)
        {
            return;
        }

        m_vertex_shader = gpu::create_library_shader_module(gpu, "passes/fullscreen.hlsl", gpu::shader_stage::vertex);
        m_fragment_shader = gpu::create_library_shader_module(gpu, "passes/velocity.hlsl", gpu::shader_stage::fragment);

        gpu::buffer_descriptor vb_descriptor{};
        vb_descriptor.size = fullscreen_triangle_vertices.size() * sizeof(float);
        vb_descriptor.usage = gpu::buffer_usage_vertex;
        vb_descriptor.hint = gpu::buffer_usage_hint::static_data;
        vb_descriptor.initial_data = fullscreen_triangle_vertices.data();
        m_vertex_buffer = gpu.create_buffer(vb_descriptor);

        gpu::bind_group_layout_descriptor layout{};
        layout.entries.push_back({0, gpu::binding_kind::texture});
        // The reprojection block is uploaded every frame from the live
        // camera and bound by offset.
        gpu::bind_group_layout_entry reproj_entry{1, gpu::binding_kind::uniform_buffer};
        reproj_entry.has_dynamic_offset = true;
        layout.entries.push_back(reproj_entry);
        m_layout = gpu.create_bind_group_layout(layout);

        gpu::vertex_buffer_layout vertex_layout{};
        vertex_layout.stride = sizeof(float) * 2;
        vertex_layout.attributes.push_back({0, 2, gpu::scalar_type::float32, 0});

        gpu::depth_state depth{};
        depth.test_enabled = false;
        depth.write_enabled = false;
        depth.compare = gpu::compare_function::always;

        gpu::blend_state blend{};
        blend.enabled = false;

        gpu::rasterizer_state rasterizer{};
        rasterizer.cull = gpu::cull_mode::none;
        rasterizer.front = gpu::front_face::counter_clockwise;
        rasterizer.polygon = gpu::polygon_mode::fill;

        gpu::pipeline_descriptor pipeline_descriptor{};
        pipeline_descriptor.vertex_shader = m_vertex_shader;
        pipeline_descriptor.fragment_shader = m_fragment_shader;
        pipeline_descriptor.vertex_buffers.push_back(vertex_layout);
        pipeline_descriptor.depth = depth;
        pipeline_descriptor.blend = blend;
        pipeline_descriptor.rasterizer = rasterizer;
        pipeline_descriptor.bind_group_layouts.push_back(m_layout);
        // The object pipelines' push range, so switching from this pipeline
        // to theirs keeps slot 0 bound.
        pipeline_descriptor.push_constant_ranges.push_back(per_draw_push_constant_range());
        // It writes its own rg16f target, without depth.
        pipeline_descriptor.attachments = {gpu::attachment_formats::single_color(gpu::texture_format::rg16_float)};
        m_pipeline = gpu.create_pipeline(pipeline_descriptor);

        // The object pipelines, rigid and skinned.
        m_draw_layout = gpu.create_bind_group_layout(draw_data_layout_descriptor());
        m_object_vertex_shader =
            gpu::create_library_shader_module(gpu, "passes/object_velocity.hlsl", gpu::shader_stage::vertex);
        m_skinned_object_vertex_shader = gpu::create_library_shader_module(
            gpu, gpu::shader_variant{"passes/object_velocity.hlsl", {{"SKINNED", "1"}}}, gpu::shader_stage::vertex);
        m_object_fragment_shader =
            gpu::create_library_shader_module(gpu, "passes/object_velocity.hlsl", gpu::shader_stage::fragment);
        m_point_object_vertex_shader = gpu::create_library_shader_module(
            gpu, gpu::shader_variant{"passes/object_velocity.hlsl", {{"POINTS", "1"}}}, gpu::shader_stage::vertex);
        m_point_object_fragment_shader = gpu::create_library_shader_module(
            gpu, gpu::shader_variant{"passes/object_velocity.hlsl", {{"POINTS", "1"}}}, gpu::shader_stage::fragment);
        m_object_pipeline = create_object_pipeline(
            m_object_vertex_shader, m_object_fragment_shader, false, gpu::primitive_topology::triangles);
        m_skinned_object_pipeline = create_object_pipeline(
            m_skinned_object_vertex_shader, m_object_fragment_shader, true, gpu::primitive_topology::triangles);
        m_line_object_pipeline = create_object_pipeline(
            m_object_vertex_shader, m_object_fragment_shader, false, gpu::primitive_topology::lines);
        m_point_object_pipeline = create_object_pipeline(
            m_point_object_vertex_shader, m_point_object_fragment_shader, false, gpu::primitive_topology::points);

        // The input bind group is built lazily by prepare(): the scene depth
        // it samples is looked up in the frame's store and rebound whenever
        // that handle changes.
        m_enabled = true;
    }

    velocity_pass::~velocity_pass()
    {
        auto& gpu = *m_device;

        for (gpu::pipeline* pipeline : {&m_pipeline,
                                        &m_object_pipeline,
                                        &m_skinned_object_pipeline,
                                        &m_line_object_pipeline,
                                        &m_point_object_pipeline})
        {
            if (pipeline->valid())
            {
                gpu.destroy(*pipeline);
                *pipeline = {};
            }
        }
        if (m_draw_layout.valid())
        {
            gpu.destroy(m_draw_layout);
            m_draw_layout = {};
        }
        for (gpu::shader_module* module : {&m_object_vertex_shader,
                                           &m_skinned_object_vertex_shader,
                                           &m_object_fragment_shader,
                                           &m_point_object_vertex_shader,
                                           &m_point_object_fragment_shader})
        {
            if (module->valid())
            {
                gpu.destroy(*module);
                *module = {};
            }
        }
        if (m_layout.valid())
        {
            gpu.destroy(m_layout);
            m_layout = {};
        }
        if (m_vertex_buffer.valid())
        {
            gpu.destroy(m_vertex_buffer);
            m_vertex_buffer = {};
        }
        if (m_fragment_shader.valid())
        {
            gpu.destroy(m_fragment_shader);
            m_fragment_shader = {};
        }
        if (m_vertex_shader.valid())
        {
            gpu.destroy(m_vertex_shader);
            m_vertex_shader = {};
        }
    }

    gpu::pipeline velocity_pass::create_object_pipeline(gpu::shader_module vertex_shader,
                                                        gpu::shader_module fragment_shader,
                                                        bool skinned,
                                                        gpu::primitive_topology topology)
    {
        // The leading position of every mesh record, with the stride each
        // draw supplies (the records differ in width); a skinned draw's
        // record also carries its joint indices and weights.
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

        // No depth attachment: the fragment stage compares against the
        // scene depth itself. Both faces rasterise, since a back face fails
        // that comparison wherever a front face covers it.
        gpu::depth_state depth{};
        depth.test_enabled = false;
        depth.write_enabled = false;
        depth.compare = gpu::compare_function::always;

        gpu::blend_state blend{};
        blend.enabled = false;

        gpu::rasterizer_state rasterizer{};
        rasterizer.cull = gpu::cull_mode::none;
        rasterizer.front = gpu::front_face::counter_clockwise;
        rasterizer.polygon = gpu::polygon_mode::fill;

        gpu::pipeline_descriptor pipeline_descriptor{};
        pipeline_descriptor.vertex_shader = vertex_shader;
        pipeline_descriptor.fragment_shader = fragment_shader;
        pipeline_descriptor.topology = topology;
        pipeline_descriptor.vertex_buffers.push_back(vertex_layout);
        pipeline_descriptor.depth = depth;
        pipeline_descriptor.blend = blend;
        pipeline_descriptor.rasterizer = rasterizer;
        pipeline_descriptor.bind_group_layouts.push_back(m_layout);
        pipeline_descriptor.bind_group_layouts.push_back(m_draw_layout);
        pipeline_descriptor.push_constant_ranges.push_back(per_draw_push_constant_range());
        pipeline_descriptor.attachments = {gpu::attachment_formats::single_color(gpu::texture_format::rg16_float)};
        return m_device->create_pipeline(pipeline_descriptor);
    }

    gpu::pipeline velocity_pass::object_pipeline(const draw_item& item) const
    {
        switch (item.mat->get_template().descriptor().topology)
        {
        case gpu::primitive_topology::lines:
            return m_line_object_pipeline;
        case gpu::primitive_topology::points:
            return m_point_object_pipeline;
        default:
            return item.mat->is_skinned() ? m_skinned_object_pipeline : m_object_pipeline;
        }
    }

    void velocity_pass::collect_moved_draws(const frame_context& ctx)
    {
        // The draws the camera sees, as the scene pass culls them: by layer,
        // then by the unjittered frustum.
        const uint32_t camera_mask = ctx.active_camera->culling_mask;
        const core::math::frustum& view_frustum = ctx.active_camera->frustum;
        for (const mesh_draw& draw : ctx.scene_draws)
        {
            if ((draw.layer_mask & camera_mask) == 0 || !writes_object_motion(draw))
            {
                continue;
            }
            if (draw.bounded && !view_frustum.intersects(draw.bounds))
            {
                continue;
            }
            m_moved.push_back(draw.item);
        }
    }

    gpu::bind_group velocity_pass::build_bind_group(gpu::texture scene_depth)
    {
        auto& gpu = *m_device;

        gpu::bind_group_descriptor bind_group_descriptor{};
        bind_group_descriptor.layout = m_layout;

        gpu::binding_value depth_slot{};
        depth_slot.binding = 0;
        depth_slot.kind = gpu::binding_kind::texture;
        depth_slot.texture_value = scene_depth;
        bind_group_descriptor.entries.push_back(depth_slot);

        gpu::binding_value reproj_slot{};
        reproj_slot.binding = 1;
        reproj_slot.kind = gpu::binding_kind::uniform_buffer;
        reproj_slot.buffer_value = gpu.upload_buffer();
        reproj_slot.size = reproj_ubo_size;
        bind_group_descriptor.entries.push_back(reproj_slot);

        return gpu.create_bind_group(bind_group_descriptor);
    }

    void velocity_pass::prepare(const frame_context& ctx)
    {
        m_action = frame_action::none;
        m_moved.clear();
        if (!m_enabled)
        {
            return;
        }

        // The target is the view's transient, new after a resize. It is
        // published every frame, drawn or not: a consumer only samples it
        // on frames that make this pass draw.
        transient_target& velocity = ctx.view_state<view_transient>(this, *m_device).target;
        velocity.follow(*m_device, *ctx.transients, frame_resources::velocity.name);
        m_target = velocity.target();
        if (!m_target.valid())
        {
            return;
        }
        ctx.resources->publish(frame_resources::velocity, velocity.texture());

        // Only the TAA resolve, motion blur and the frame generator read
        // the motion vectors; with none running this frame there is nothing
        // to write.
        if (!ctx.post.taa.enabled && !motion_blur_active(ctx.post.motion_blur) && !ctx.frame_generation)
        {
            return;
        }

        auto& gpu = *m_device;

        // No camera, or no scene depth to reconstruct positions from: clear
        // the motion to zero so the TAA resolve falls back to same-pixel
        // history. The renderer drops the previous view-projection across
        // such a frame, so the next camera frame starts fresh (zero motion)
        // rather than reprojecting across the gap.
        const gpu::texture scene_depth = ctx.resources->get(frame_resources::scene_depth);
        if (ctx.active_camera == nullptr || !scene_depth.valid())
        {
            m_action = frame_action::clear;
            return;
        }

        // Build the current unjittered view-projection (the camera's
        // matrices are clean; the scene pass applies frame_context::jitter
        // on top of them, and the shader subtracts it again).
        const core::math::mat4& view = ctx.active_camera->view;
        const core::math::mat4& projection = ctx.active_camera->projection;
        const core::math::mat4 view_proj = projection * view;

        // Without a usable previous matrix (first camera frame, camera
        // switch, the frame after a no-camera frame) reproject against this
        // frame so every pixel reports zero motion.
        const core::math::mat4& prev_view_proj = ctx.has_prev_view_projection ? ctx.prev_view_projection : view_proj;
        reprojection_block block{};
        block.reprojection = camera_reprojection(view_proj, prev_view_proj);
        block.jitter = core::math::vec4{ctx.jitter.x, ctx.jitter.y, 0.0f, 0.0f};
        // The scene pass rasterised with the jittered projection: the
        // object pipelines place their vertices with it too, so each covers
        // the pixels it covered in the scene depth.
        block.jittered_view_projection = jitter_projection(projection, ctx.jitter) * view;
        block.view_projection = view_proj;
        block.previous_view_projection = prev_view_proj;
        block.inverse_projection = core::math::inverse(projection);
        block.depth_tolerance =
            core::math::vec4{object_velocity_depth_tolerance, object_velocity_depth_bias, 0.0f, 0.0f};
        m_reproj_offset = gpu::upload(gpu, &block, reproj_ubo_size).dynamic_offset();

        // Across a camera cut nothing reprojects: the camera reports no
        // motion (the renderer gives no previous view-projection) and the
        // draws' previous placements belong to before the cut.
        if (!ctx.camera_cut)
        {
            collect_moved_draws(ctx);
        }

        // Bind the view's scene depth. A resized scene target swaps its
        // attachment, so compare against the one the view's bind group was
        // built with and rebuild on change (its first camera frame
        // included).
        auto& input = ctx.view_state<view_bind_group<1>>(this, *m_device);
        if (!input.matches({scene_depth}))
        {
            input.reset(build_bind_group(scene_depth), {scene_depth});
        }
        m_bind_group = input.group;
        m_action = frame_action::draw;
    }

    void velocity_pass::record(gpu::command_encoder& encoder, const frame_context& /*ctx*/)
    {
        if (m_action == frame_action::none)
        {
            return;
        }

        gpu::render_pass_descriptor descriptor{};
        descriptor.target = m_target;
        descriptor.color[0].load = gpu::load_op::clear;
        descriptor.color[0].clear_color = {0.0f, 0.0f, 0.0f, 0.0f};
        descriptor.use_depth = false;

        auto pass_encoder = encoder.begin_render_pass(descriptor);
        if (m_action == frame_action::draw)
        {
            pass_encoder->set_pipeline(m_pipeline);
            pass_encoder->set_bind_group(0, m_bind_group, {&m_reproj_offset, 1});
            pass_encoder->set_vertex_buffer(0, m_vertex_buffer, 0, 0);
            pass_encoder->draw(3);

            // The moved draws over the camera motion.
            gpu::pipeline bound_pipeline{};
            gpu::bind_group bound_draw_group{};
            for (const draw_item& item : m_moved)
            {
                const gpu::pipeline pipeline = object_pipeline(item);
                if (!pipeline.valid())
                {
                    continue;
                }
                if (pipeline != bound_pipeline)
                {
                    pass_encoder->set_pipeline(pipeline);
                    pass_encoder->set_bind_group(0, m_bind_group, {&m_reproj_offset, 1});
                    bound_pipeline = pipeline;
                    bound_draw_group = {};
                }
                bind_per_draw(*pass_encoder, item, draw_slot, bound_draw_group);
                pass_encoder->set_vertex_buffer(0, item.vertex_buffer, 0, item.vertex_stride);
                if (item.index_buffer.valid())
                {
                    pass_encoder->set_index_buffer(item.index_buffer, item.index_format);
                    pass_encoder->draw_indexed(
                        item.index_count, item.instance_count, item.first_index, item.vertex_offset);
                }
                else
                {
                    pass_encoder->draw(
                        item.vertex_count, item.instance_count, static_cast<uint32_t>(item.vertex_offset));
                }
            }
        }
        pass_encoder->end();
    }
} // namespace rendering_engine
