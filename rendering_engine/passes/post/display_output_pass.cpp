// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/passes/post/display_output_pass.hpp>

#include <algorithm>

#include <rendering_engine/gpu/bind_group.hpp>
#include <rendering_engine/gpu/buffer.hpp>
#include <rendering_engine/gpu/device.hpp>
#include <rendering_engine/gpu/pipeline.hpp>
#include <rendering_engine/gpu/render_target.hpp>
#include <rendering_engine/gpu/shader.hpp>
#include <rendering_engine/gpu/shader_hot_reload.hpp>
#include <rendering_engine/passes/post/fullscreen_triangle.hpp>

namespace
{
    // u_display in shaders/passes/display_output.hlsl: { int encoding,
    // float paperWhite, int encodesSrgb, int pad }.
    struct display_constants
    {
        int32_t encoding{0};
        float paper_white{0.0f};
        int32_t encodes_srgb{0};
        int32_t pad{0};
    };
    static_assert(sizeof(display_constants) == 16, "the constants fill one std140 vec4");
} // namespace

namespace rendering_engine
{
    display_output_pass::display_output_pass(gpu::device& device) : m_device(&device)
    {
        auto& gpu = *m_device;

        m_vertex_shader = gpu::create_library_shader_module(gpu, "passes/fullscreen.hlsl", gpu::shader_stage::vertex);
        m_fragment_shader =
            gpu::create_library_shader_module(gpu, "passes/display_output.hlsl", gpu::shader_stage::fragment);

        // Three vec2 vertices for the oversized fullscreen triangle.
        gpu::buffer_descriptor vb_descriptor{};
        vb_descriptor.size = fullscreen_triangle_vertices.size() * sizeof(float);
        vb_descriptor.usage = gpu::buffer_usage_vertex;
        vb_descriptor.hint = gpu::buffer_usage_hint::static_data;
        vb_descriptor.initial_data = fullscreen_triangle_vertices.data();
        m_vertex_buffer = gpu.create_buffer(vb_descriptor);

        gpu::bind_group_layout_descriptor input_layout{};
        input_layout.entries.push_back({0, gpu::binding_kind::texture});
        gpu::bind_group_layout_entry constants_entry{1, gpu::binding_kind::uniform_buffer};
        constants_entry.has_dynamic_offset = true;
        input_layout.entries.push_back(constants_entry);
        m_input_layout = gpu.create_bind_group_layout(input_layout);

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
        // The swapchain, without depth, in whatever format its encoding
        // gives it (the device builds that variant when it is first drawn
        // with).
        pipeline_descriptor.attachments = {gpu::attachment_formats::backbuffer(false)};
        m_pipeline = gpu.create_pipeline(pipeline_descriptor);
    }

    display_output_pass::~display_output_pass()
    {
        auto& gpu = *m_device;
        for (const input_group& input : m_inputs)
        {
            if (input.group.valid())
            {
                gpu.destroy(input.group);
            }
        }
        if (m_pipeline.valid())
        {
            gpu.destroy(m_pipeline);
        }
        if (m_input_layout.valid())
        {
            gpu.destroy(m_input_layout);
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

    void display_output_pass::prepare(const frame_context& ctx)
    {
        const color_target composition = ctx.resources->get(frame_resources::composition);
        m_target = ctx.resources->get(frame_resources::swapchain);
        // Without HDR output the composition is the swapchain itself.
        m_draw = composition.texture.valid() && m_target.valid();
        if (!m_draw)
        {
            return;
        }
        // A new composition texture (the first frame, a resize) gets a new
        // group in place of the one used less recently; releasing it
        // mid-frame is safe, the device defers the destroy until the command
        // buffers that used it retire.
        const auto found = std::find_if(m_inputs.begin(),
                                        m_inputs.end(),
                                        [&](const input_group& input)
                                        { return input.group.valid() && input.texture == composition.texture; });
        if (found != m_inputs.end())
        {
            m_input = static_cast<std::size_t>(found - m_inputs.begin());
        }
        else
        {
            m_input = 1 - m_input;
            input_group& input = m_inputs[m_input];
            if (input.group.valid())
            {
                m_device->destroy(input.group);
            }
            gpu::bind_group_descriptor descriptor{};
            descriptor.layout = m_input_layout;
            gpu::binding_value composition_slot{};
            composition_slot.binding = 0;
            composition_slot.kind = gpu::binding_kind::texture;
            composition_slot.texture_value = composition.texture;
            descriptor.entries.push_back(composition_slot);
            gpu::binding_value constants_slot{};
            constants_slot.binding = 1;
            constants_slot.kind = gpu::binding_kind::uniform_buffer;
            constants_slot.buffer_value = m_device->upload_buffer();
            constants_slot.size = sizeof(display_constants);
            descriptor.entries.push_back(constants_slot);
            input.group = m_device->create_bind_group(descriptor);
            input.texture = composition.texture;
        }

        display_constants constants{};
        constants.encoding = static_cast<int32_t>(m_device->active_display_encoding());
        constants.paper_white = m_paper_white;
        constants.encodes_srgb = m_device->swapchain_encodes_srgb() ? 1 : 0;
        m_constants_offset = gpu::upload(*m_device, &constants, sizeof(constants)).dynamic_offset();
    }

    void display_output_pass::record(gpu::command_encoder& encoder, const frame_context& /*ctx*/)
    {
        if (!m_draw)
        {
            return;
        }
        gpu::render_pass_descriptor descriptor{};
        descriptor.target = m_target;
        // The fullscreen triangle covers every pixel.
        descriptor.color[0].load = gpu::load_op::dont_care;
        descriptor.use_depth = false;

        auto pass_encoder = encoder.begin_render_pass(descriptor);
        pass_encoder->set_pipeline(m_pipeline);
        pass_encoder->set_bind_group(0, m_inputs[m_input].group, {&m_constants_offset, 1});
        pass_encoder->set_vertex_buffer(0, m_vertex_buffer, 0, 0);
        pass_encoder->draw(3);
        pass_encoder->end();
    }
} // namespace rendering_engine
