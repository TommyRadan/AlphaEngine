// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/passes/post/taa_pass.hpp>

#include <array>
#include <string>

#include <rendering_engine/gpu/bind_group.hpp>
#include <rendering_engine/gpu/buffer.hpp>
#include <rendering_engine/gpu/device.hpp>
#include <rendering_engine/gpu/pipeline.hpp>
#include <rendering_engine/gpu/render_target.hpp>
#include <rendering_engine/gpu/shader.hpp>
#include <rendering_engine/gpu/shader_hot_reload.hpp>
#include <rendering_engine/passes/post/fullscreen_triangle.hpp>
#include <rendering_engine/passes/post/taa_resolve_math.hpp>

namespace
{
    // The resolve's params block: {1/width, 1/height, history feedback,
    // variance gamma}, one std140 vec4.
    constexpr size_t taa_ubo_size = 16;

    // The history and the resolved scene colour share the HDR format.
    constexpr rendering_engine::gpu::texture_format history_format =
        rendering_engine::gpu::texture_format::rgba16_float;
} // namespace

namespace rendering_engine
{
    taa_pass::taa_pass(gpu::device& device, uint32_t width, uint32_t height) : m_device(&device)
    {
        auto& gpu = *m_device;

        // Degenerate backbuffer (no settings, zero-sized window): leave the
        // pass disabled so the scene colour flows on unresolved.
        if (width == 0 || height == 0)
        {
            return;
        }

        m_vertex_shader =
            gpu::create_library_shader_module(gpu, "passes/fullscreen.vert.glsl", gpu::shader_stage::vertex);
        m_resolve_shader =
            gpu::create_library_shader_module(gpu, "passes/taa_resolve.frag.glsl", gpu::shader_stage::fragment);

        gpu::buffer_descriptor vb_descriptor{};
        vb_descriptor.size = fullscreen_triangle_vertices.size() * sizeof(float);
        vb_descriptor.usage = gpu::buffer_usage_vertex;
        vb_descriptor.hint = gpu::buffer_usage_hint::static_data;
        vb_descriptor.initial_data = fullscreen_triangle_vertices.data();
        m_vertex_buffer = gpu.create_buffer(vb_descriptor);

        gpu::bind_group_layout_descriptor resolve_layout{};
        for (uint32_t binding = 0; binding < 4; ++binding)
        {
            resolve_layout.entries.push_back({binding, gpu::binding_kind::texture});
        }
        gpu::bind_group_layout_entry params_entry{4, gpu::binding_kind::uniform_buffer};
        params_entry.has_dynamic_offset = true;
        resolve_layout.entries.push_back(params_entry);
        m_resolve_layout = gpu.create_bind_group_layout(resolve_layout);

        create_history(m_history, width, height);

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
        pipeline_descriptor.fragment_shader = m_resolve_shader;
        pipeline_descriptor.vertex_buffers.push_back(vertex_layout);
        pipeline_descriptor.depth = depth;
        pipeline_descriptor.blend = blend;
        pipeline_descriptor.rasterizer = rasterizer;
        pipeline_descriptor.bind_group_layouts.push_back(m_resolve_layout);
        // It writes the history half and the resolved scene colour, both
        // rgba16f, without depth.
        gpu::attachment_formats formats{};
        formats.color[0] = history_format;
        formats.color[1] = history_format;
        formats.color_count = 2;
        pipeline_descriptor.attachments = {formats};
        m_resolve_pipeline = gpu.create_pipeline(pipeline_descriptor);

        m_enabled = true;
    }

    taa_pass::~taa_pass()
    {
        auto& gpu = *m_device;
        destroy_bind_groups();
        destroy_targets();
        m_output.release(gpu);
        destroy_history(m_history);
        if (m_resolve_pipeline.valid())
        {
            gpu.destroy(m_resolve_pipeline);
        }
        if (m_resolve_layout.valid())
        {
            gpu.destroy(m_resolve_layout);
        }
        if (m_vertex_buffer.valid())
        {
            gpu.destroy(m_vertex_buffer);
        }
        if (m_resolve_shader.valid())
        {
            gpu.destroy(m_resolve_shader);
        }
        if (m_vertex_shader.valid())
        {
            gpu.destroy(m_vertex_shader);
        }
    }

    void taa_pass::create_history(taa_view_history& history, uint32_t width, uint32_t height)
    {
        auto& gpu = *m_device;
        for (gpu::texture& texture : history.textures)
        {
            gpu::texture_descriptor descriptor{};
            descriptor.dimension = gpu::texture_dimension::d2;
            descriptor.format = history_format;
            descriptor.width = width;
            descriptor.height = height;
            descriptor.mipmaps = false;
            descriptor.usage = gpu::texture_usage_default | gpu::texture_usage_render_attachment;
            // Linear and clamped: the Catmull-Rom fetch folds its inner taps
            // into bilinear ones, and taps past the edge repeat it.
            descriptor.min_filter = gpu::filter_mode::linear;
            descriptor.mag_filter = gpu::filter_mode::linear;
            descriptor.mipmap_filter = gpu::mipmap_mode::none;
            descriptor.address_u = gpu::address_mode::clamp_edge;
            descriptor.address_v = gpu::address_mode::clamp_edge;
            descriptor.address_w = gpu::address_mode::clamp_edge;
            texture = gpu.create_texture(descriptor);
        }
        history.width = width;
        history.height = height;
        history.write_index = 0;
        history.valid = false;
    }

    void taa_pass::destroy_history(taa_view_history& history)
    {
        for (gpu::texture& texture : history.textures)
        {
            if (texture.valid())
            {
                m_device->destroy(texture);
                texture = {};
            }
        }
        history.valid = false;
    }

    void taa_pass::rebuild_targets()
    {
        destroy_targets();
        for (size_t index = 0; index < m_targets.size(); ++index)
        {
            gpu::render_target_descriptor descriptor{};
            descriptor.color.push_back({history_format, m_history.textures[index]});
            descriptor.color.push_back({history_format, m_output.texture()});
            descriptor.width = m_output.width();
            descriptor.height = m_output.height();
            descriptor.with_depth = false;
            m_targets[index] = m_device->create_render_target(descriptor);
        }
    }

    void taa_pass::destroy_targets()
    {
        for (gpu::render_target& target : m_targets)
        {
            if (target.valid())
            {
                m_device->destroy(target);
                target = {};
            }
        }
    }

    void taa_pass::rebuild_bind_groups(gpu::texture current_color, gpu::texture velocity, gpu::texture depth)
    {
        auto& gpu = *m_device;
        // Safe mid-frame: the device defers the destroy until the command
        // buffer that may still reference the old groups has retired.
        destroy_bind_groups();
        for (size_t index = 0; index < m_bind_groups.size(); ++index)
        {
            gpu::bind_group_descriptor descriptor{};
            descriptor.layout = m_resolve_layout;
            // The half being written samples the other half as history.
            const std::array<gpu::texture, 4> textures = {
                current_color, m_history.textures[1 - index], velocity, depth};
            for (uint32_t binding = 0; binding < textures.size(); ++binding)
            {
                gpu::binding_value slot{};
                slot.binding = binding;
                slot.kind = gpu::binding_kind::texture;
                slot.texture_value = textures[binding];
                descriptor.entries.push_back(slot);
            }
            gpu::binding_value params_slot{};
            params_slot.binding = 4;
            params_slot.kind = gpu::binding_kind::uniform_buffer;
            params_slot.buffer_value = gpu.upload_buffer();
            params_slot.size = taa_ubo_size;
            descriptor.entries.push_back(params_slot);
            m_bind_groups[index] = gpu.create_bind_group(descriptor);
        }
        m_bound_current = current_color;
        m_bound_velocity = velocity;
        m_bound_depth = depth;
    }

    void taa_pass::destroy_bind_groups()
    {
        for (gpu::bind_group& group : m_bind_groups)
        {
            if (group.valid())
            {
                m_device->destroy(group);
                group = {};
            }
        }
        m_bound_current = {};
        m_bound_velocity = {};
        m_bound_depth = {};
    }

    void taa_pass::resize(uint32_t width, uint32_t height)
    {
        if (!m_enabled || width == 0 || height == 0)
        {
            return;
        }
        // Runs between frames; the device defers the releases until no
        // command buffer still samples them. The targets and bind groups
        // over the old history go with it, and the next prepare() rebuilds
        // them.
        destroy_bind_groups();
        destroy_targets();
        destroy_history(m_history);
        create_history(m_history, width, height);
    }

    void taa_pass::prepare(const frame_context& ctx)
    {
        m_draw = false;
        if (!m_enabled)
        {
            return;
        }

        const gpu::texture current = ctx.resources->get(frame_resources::scene_color).texture;
        const gpu::texture velocity = ctx.resources->get(frame_resources::velocity);
        const gpu::texture depth = ctx.resources->get(frame_resources::scene_depth);
        const bool output_changed = m_output.follow(*m_device, *ctx.transients, frame_resources::scene_color.name);
        if (!current.valid() || !velocity.valid() || !depth.valid() || !m_output.target().valid())
        {
            return;
        }

        // The history follows the size of the image it accumulates.
        if (m_history.width != m_output.width() || m_history.height != m_output.height())
        {
            destroy_bind_groups();
            destroy_targets();
            destroy_history(m_history);
            create_history(m_history, m_output.width(), m_output.height());
        }
        if (output_changed || !m_targets[0].valid())
        {
            rebuild_targets();
        }
        if (current != m_bound_current || velocity != m_bound_velocity || depth != m_bound_depth ||
            !m_bind_groups[0].valid())
        {
            rebuild_bind_groups(current, velocity, depth);
        }

        // The history belongs to the camera it was accumulated from and to
        // the frame before this one. A frame with no camera or with a
        // different one, a camera cut, or the first frame after temporal AA
        // was switched back on (the pass did not run the frame before)
        // restarts it, so nothing ghosts against a stale image.
        const bool followed_last_frame =
            m_history.last_frame.has_value() && *m_history.last_frame + 1 == ctx.frame_index;
        if (ctx.active_camera == nullptr || ctx.active_camera_handle != m_history.camera || ctx.camera_cut ||
            !followed_last_frame)
        {
            m_history.valid = false;
        }
        m_history.last_frame = ctx.frame_index;
        m_history.camera = ctx.active_camera != nullptr ? ctx.active_camera_handle : camera_proxy_handle{};

        const float feedback = m_history.valid ? ctx.post.taa.feedback : 0.0f;
        const std::array<float, 4> params = {1.0f / static_cast<float>(m_output.width()),
                                             1.0f / static_cast<float>(m_output.height()),
                                             feedback,
                                             taa_variance_gamma};
        m_params_offset = gpu::upload(*m_device, params.data(), taa_ubo_size).dynamic_offset();

        ctx.resources->publish(frame_resources::scene_color, color_target{m_output.target(), m_output.texture()});

        // This frame's half holds a real frame of this camera once record()
        // draws it: the next frame reads it as history.
        m_draw_index = m_history.write_index;
        m_history.write_index = 1u - m_history.write_index;
        m_history.valid = ctx.active_camera != nullptr;
        m_draw = true;
    }

    void taa_pass::record(gpu::command_encoder& encoder, const frame_context& /*ctx*/)
    {
        if (!m_draw)
        {
            return;
        }

        gpu::render_pass_descriptor descriptor{};
        descriptor.target = m_targets[m_draw_index];
        for (uint32_t i = 0; i < 2; ++i)
        {
            descriptor.color[i].load = gpu::load_op::clear;
            descriptor.color[i].store = gpu::store_op::store;
        }
        descriptor.use_depth = false;

        auto pass_encoder = encoder.begin_render_pass(descriptor);
        pass_encoder->set_pipeline(m_resolve_pipeline);
        pass_encoder->set_bind_group(0, m_bind_groups[m_draw_index], {&m_params_offset, 1});
        pass_encoder->set_vertex_buffer(0, m_vertex_buffer, 0, 0);
        pass_encoder->draw(3);
        pass_encoder->end();
    }
} // namespace rendering_engine
