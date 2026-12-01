// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/passes/post/fxaa_pass.hpp>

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
#include <rendering_engine/render_texture.hpp>

namespace
{
    // The filter itself is shaders/passes/fxaa.frag.glsl, drawn over the
    // shared fullscreen triangle. u_fxaa.rcp_frame.xy is (1/width,
    // 1/height), the per-texel step the edge search walks by; std140
    // rounds the vec2 up to a vec4.
    constexpr size_t rcp_frame_size = 4 * sizeof(float);
} // namespace

namespace rendering_engine
{
    // The input groups of one view: two cached inputs — the two halves of
    // the TAA ping-pong, or just the LDR target — and the slot the next miss
    // is built into.
    struct fxaa_pass::view_state final : pass_view_state
    {
        struct bound_input
        {
            gpu::texture texture{};
            gpu::bind_group bind_group{};
        };

        explicit view_state(gpu::device& device) : device(&device) {}

        ~view_state() override
        {
            for (bound_input& input : inputs)
            {
                if (input.bind_group.valid())
                {
                    device->destroy(input.bind_group);
                }
            }
        }

        view_state(const view_state&) = delete;
        view_state& operator=(const view_state&) = delete;

        // The bind group for @p input_color: the cached one when the handle
        // was bound before, otherwise a new group built into the slot the
        // cache rotates to (releasing whatever it held).
        gpu::bind_group bind_group_for(gpu::texture input_color, gpu::bind_group_layout layout)
        {
            for (const bound_input& input : inputs)
            {
                if (input.bind_group.valid() && input.texture == input_color)
                {
                    return input.bind_group;
                }
            }

            // Miss: build into the rotating slot. Releasing what it held is
            // safe mid-frame — the device defers the destroy until the
            // command buffer that may still reference the old group has
            // retired — and with two slots the TAA ping-pong pair stays
            // resident while a resize's stale handles rotate out over two
            // frames.
            bound_input& slot = inputs[next_slot];
            next_slot = (next_slot + 1) % inputs.size();
            if (slot.bind_group.valid())
            {
                device->destroy(slot.bind_group);
                slot = {};
            }

            gpu::bind_group_descriptor descriptor{};
            descriptor.layout = layout;

            gpu::binding_value ldr_color_slot{};
            ldr_color_slot.binding = 0;
            ldr_color_slot.kind = gpu::binding_kind::texture;
            ldr_color_slot.texture_value = input_color;
            descriptor.entries.push_back(ldr_color_slot);

            gpu::binding_value rcp_frame_slot{};
            rcp_frame_slot.binding = 1;
            rcp_frame_slot.kind = gpu::binding_kind::uniform_buffer;
            rcp_frame_slot.buffer_value = device->upload_buffer();
            rcp_frame_slot.size = rcp_frame_size;
            descriptor.entries.push_back(rcp_frame_slot);

            slot.bind_group = device->create_bind_group(descriptor);
            slot.texture = input_color;
            return slot.bind_group;
        }

        gpu::device* device;
        std::array<bound_input, 2> inputs{};
        size_t next_slot{0};
    };

    fxaa_pass::fxaa_pass(gpu::device& device) : m_device(&device)
    {
        auto& gpu = *m_device;

        m_vertex_shader =
            gpu::create_library_shader_module(gpu, "passes/fullscreen.vert.glsl", gpu::shader_stage::vertex);
        m_fragment_shader =
            gpu::create_library_shader_module(gpu, "passes/fxaa.frag.glsl", gpu::shader_stage::fragment);

        // Three vec2 vertices for the oversized fullscreen triangle.
        gpu::buffer_descriptor vb_descriptor{};
        vb_descriptor.size = fullscreen_triangle_vertices.size() * sizeof(float);
        vb_descriptor.usage = gpu::buffer_usage_vertex;
        vb_descriptor.hint = gpu::buffer_usage_hint::static_data;
        vb_descriptor.initial_data = fullscreen_triangle_vertices.data();
        m_vertex_buffer = gpu.create_buffer(vb_descriptor);

        gpu::bind_group_layout_descriptor input_layout{};
        input_layout.entries.push_back({0, gpu::binding_kind::texture});
        gpu::bind_group_layout_entry rcp_frame_entry{1, gpu::binding_kind::uniform_buffer};
        rcp_frame_entry.has_dynamic_offset = true;
        input_layout.entries.push_back(rcp_frame_entry);
        m_input_layout = gpu.create_bind_group_layout(input_layout);

        // The input bind groups are built lazily by prepare(), per view: the
        // image it samples (the TAA resolve or the LDR target) is looked up
        // in the view's store and a group is built the first time a handle
        // is seen.

        // Fullscreen triangle: depth disabled, blend disabled, no culling
        // so the triangle's winding is irrelevant. The vertex shader reads
        // a single vec2 attribute from @ref m_vertex_buffer.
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
        pipeline_descriptor.bind_group_layouts.push_back(m_input_layout);

        // It writes the view's output, without depth: the backbuffer or a
        // render texture.
        pipeline_descriptor.attachments = {gpu::attachment_formats::backbuffer(false),
                                           gpu::attachment_formats::single_color(render_texture::format)};
        m_pipeline = gpu.create_pipeline(pipeline_descriptor);
    }

    fxaa_pass::~fxaa_pass()
    {
        auto& gpu = *m_device;
        if (m_pipeline.valid())
        {
            gpu.destroy(m_pipeline);
            m_pipeline = {};
        }
        if (m_input_layout.valid())
        {
            gpu.destroy(m_input_layout);
            m_input_layout = {};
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

    void fxaa_pass::prepare(const frame_context& ctx)
    {
        // Sample the tonemap output. Its handle changes when the renderer
        // recreates the target (a resize), so look the group up by handle
        // and build one on a miss — the first frame included.
        view_state& state = ctx.view_state<view_state>(this, *m_device);
        const gpu::texture input = ctx.resources->get(frame_resources::ldr_color).texture;
        m_input_bind_group = state.bind_group_for(input, m_input_layout);
        m_output = ctx.resources->get(frame_resources::output);

        // FXAA is the alternative to temporal AA, which resolves the edges
        // earlier, in HDR: with temporal AA running it copies, as it does
        // while it is switched off, through a zero step (see the class
        // comment).
        const bool apply = ctx.post.fxaa.enabled && !ctx.post.taa.enabled;
        const uint32_t width = apply ? ctx.output_width : 0;
        const uint32_t height = apply ? ctx.output_height : 0;
        const float rcp_x = (width != 0) ? 1.0f / static_cast<float>(width) : 0.0f;
        const float rcp_y = (height != 0) ? 1.0f / static_cast<float>(height) : 0.0f;
        const std::array<float, 4> rcp_frame = {rcp_x, rcp_y, 0.0f, 0.0f};
        m_rcp_frame_offset = gpu::upload(*m_device, rcp_frame.data(), rcp_frame_size).dynamic_offset();
    }

    void fxaa_pass::record(gpu::command_encoder& encoder, const frame_context& /*ctx*/)
    {
        if (!m_output.target.valid())
        {
            return;
        }
        gpu::render_pass_descriptor descriptor{};
        descriptor.target = m_output.target;
        // The fullscreen triangle covers every pixel of the view's
        // rectangle. The first view to write the target clears all of it,
        // which keeps the pixels no view covers in a known state; a later
        // view keeps what the earlier ones drew.
        descriptor.color[0].load = m_output.clear ? gpu::load_op::clear : gpu::load_op::load;
        descriptor.color[0].clear_color = {0.0f, 0.0f, 0.0f, 1.0f};
        descriptor.use_depth = false;

        auto pass_encoder = encoder.begin_render_pass(descriptor);
        const view_rect& rect = m_output.viewport;
        pass_encoder->set_viewport(rect.x, rect.y, static_cast<int>(rect.width), static_cast<int>(rect.height));
        pass_encoder->set_pipeline(m_pipeline);
        pass_encoder->set_bind_group(0, m_input_bind_group, {&m_rcp_frame_offset, 1});
        pass_encoder->set_vertex_buffer(0, m_vertex_buffer, 0, 0);
        pass_encoder->draw(3);
        pass_encoder->end();
    }
} // namespace rendering_engine
