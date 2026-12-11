// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/passes/ui_pass.hpp>

#include <algorithm>

#include <core/math/mat4.hpp>
#include <rendering_engine/display_output.hpp>
#include <rendering_engine/gpu/buffer.hpp>
#include <rendering_engine/gpu/device.hpp>
#include <rendering_engine/gpu/pipeline.hpp>
#include <rendering_engine/gpu/render_target.hpp>
#include <rendering_engine/gpu/shader.hpp>
#include <rendering_engine/gpu/shader_hot_reload.hpp>
#include <rendering_engine/materials/material.hpp>
#include <rendering_engine/materials/material_template.hpp>
#include <rendering_engine/materials/pipeline_variant.hpp>
#include <rendering_engine/materials/ui_material.hpp>
#include <rendering_engine/passes/post/fullscreen_triangle.hpp>
#include <rendering_engine/passes/ui_backdrop.hpp>

namespace rendering_engine
{
    namespace
    {
        // u_blur in shaders/passes/ui_backdrop_blur.hlsl, padded to the size of the backdrop's block, which the
        // groups of both steps bind.
        struct backdrop_blur_block
        {
            float direction[2];
            float sigma;
            float taps;
            float pad[4];
        };

        // u_backdrop in shaders/passes/ui_backdrop.hlsl: the rect's corners in pixels and its corner radius.
        struct backdrop_draw_block
        {
            float rect[4];
            float params[4];
        };

        static_assert(sizeof(backdrop_blur_block) == sizeof(backdrop_draw_block), "both blocks share one binding size");
    } // namespace

    ui_pass::ui_pass(gpu::device& device, uint32_t width, uint32_t height)
        : m_device(&device), m_width(width), m_height(height)
    {
        m_frame_layout = m_device->create_bind_group_layout(ui_material::frame_layout_descriptor());
        m_recorder = std::make_unique<ui_draw_recorder>(device, m_frame_layout);
    }

    ui_pass::~ui_pass()
    {
        auto& gpu = *m_device;
        m_recorder.reset();
        release_backdrop_targets();
        for (const gpu::pipeline pipeline : {m_blur_pipeline, m_backdrop_pipeline})
        {
            if (pipeline.valid())
            {
                gpu.destroy(pipeline);
            }
        }
        if (m_backdrop_layout.valid())
        {
            gpu.destroy(m_backdrop_layout);
        }
        if (m_fullscreen_vertices.valid())
        {
            gpu.destroy(m_fullscreen_vertices);
        }
        for (const gpu::shader_module shader : {m_fullscreen_shader, m_blur_shader, m_backdrop_shader})
        {
            if (shader.valid())
            {
                gpu.destroy(shader);
            }
        }
        if (m_frame_layout.valid())
        {
            gpu.destroy(m_frame_layout);
        }
    }

    gpu::bind_group_layout ui_pass::frame_bind_group_layout() const
    {
        return m_frame_layout;
    }

    void ui_pass::resize(uint32_t width, uint32_t height)
    {
        // The block is uploaded afresh every frame, so the new size only
        // needs noting.
        m_width = width;
        m_height = height;
    }

    void ui_pass::prepare(const frame_context& ctx)
    {
        // Inside the frame bracket, where the upload allocator hands out
        // this frame's slices. The world panels' canvases were prepared on
        // their own recorder ahead of the views; this one serves the screen.
        m_target = ctx.resources->get(frame_resources::composition).target;
        m_recorder->begin_frame();
        m_recorder->prepare(ctx.ui_draws, m_width, m_height, false);
        m_recorder->end_frame();
        const std::span<const ui_draw> items = m_recorder->draws();

        // Each draw that carries a panel's backdrop: the blur's constants and regions, while the composition is a
        // texture the blur can read (the renderer composes off the swapchain while a backdrop is drawn).
        m_backdrops.clear();
        const gpu::texture composition = ctx.resources->get(frame_resources::composition).texture;
        bool any = false;
        for (const ui_draw& draw : items)
        {
            any = any || draw.backdrop.has_value();
        }
        if (!any || !composition.valid() || !ensure_backdrop_pipelines())
        {
            release_backdrop_targets();
            return;
        }
        ensure_backdrop_targets(composition);
        const ui_scissor whole = full_scissor(m_width, m_height);
        for (std::size_t index = 0; index < items.size(); ++index)
        {
            const ui_draw& draw = items[index];
            if (!draw.backdrop || draw.backdrop->blur <= 0.0f)
            {
                continue;
            }
            const ui_scissor clip = draw.clip ? resolve_scissor(*draw.clip, m_width, m_height) : whole;
            backdrop_step step;
            step.draw = index;
            step.draw_scissor = backdrop_draw_scissor(*draw.backdrop, clip, m_width, m_height);
            if (step.draw_scissor.empty())
            {
                continue;
            }
            const ui_backdrop_blur_plan plan = plan_ui_backdrop_blur(draw.backdrop->blur);
            step.blur_scissor =
                backdrop_blur_scissor(step.draw_scissor, plan, m_width, m_height, m_backdrop_width, m_backdrop_height);
            backdrop_blur_block blur{};
            blur.sigma = plan.sigma;
            blur.taps = static_cast<float>(plan.taps);
            blur.direction[0] = 1.0f / static_cast<float>(m_backdrop_width);
            step.horizontal_offset = gpu::upload(*m_device, &blur, sizeof(blur)).dynamic_offset();
            blur.direction[0] = 0.0f;
            blur.direction[1] = 1.0f / static_cast<float>(m_backdrop_height);
            step.vertical_offset = gpu::upload(*m_device, &blur, sizeof(blur)).dynamic_offset();
            const core::math::vec2 size{static_cast<float>(m_width), static_cast<float>(m_height)};
            const core::math::vec2 low = draw.backdrop->rect.resolved_min(size);
            const core::math::vec2 high = draw.backdrop->rect.resolved_max(size);
            backdrop_draw_block block{{low.x, low.y, high.x, high.y}, {draw.backdrop->radius, 0.0f, 0.0f, 0.0f}};
            step.draw_offset = gpu::upload(*m_device, &block, sizeof(block)).dynamic_offset();
            m_backdrops.push_back(step);
        }
    }

    bool ui_pass::ensure_backdrop_pipelines()
    {
        if (m_backdrop_pipeline.valid() || m_backdrop_failed)
        {
            return m_backdrop_pipeline.valid();
        }
        auto& gpu = *m_device;
        m_fullscreen_shader =
            gpu::create_library_shader_module(gpu, "passes/fullscreen.hlsl", gpu::shader_stage::vertex);
        m_blur_shader =
            gpu::create_library_shader_module(gpu, "passes/ui_backdrop_blur.hlsl", gpu::shader_stage::fragment);
        m_backdrop_shader =
            gpu::create_library_shader_module(gpu, "passes/ui_backdrop.hlsl", gpu::shader_stage::fragment);
        if (!m_fullscreen_shader.valid() || !m_blur_shader.valid() || !m_backdrop_shader.valid())
        {
            m_backdrop_failed = true;
            return false;
        }

        gpu::buffer_descriptor vertices{};
        vertices.size = fullscreen_triangle_vertices.size() * sizeof(float);
        vertices.usage = gpu::buffer_usage_vertex;
        vertices.hint = gpu::buffer_usage_hint::static_data;
        vertices.initial_data = fullscreen_triangle_vertices.data();
        m_fullscreen_vertices = gpu.create_buffer(vertices);

        gpu::bind_group_layout_descriptor layout{};
        layout.entries.push_back({0, gpu::binding_kind::texture});
        gpu::bind_group_layout_entry constants{1, gpu::binding_kind::uniform_buffer};
        constants.has_dynamic_offset = true;
        layout.entries.push_back(constants);
        m_backdrop_layout = gpu.create_bind_group_layout(layout);

        gpu::vertex_buffer_layout vertex_layout{};
        vertex_layout.stride = sizeof(float) * 2;
        vertex_layout.attributes.push_back({0, 2, gpu::scalar_type::float32, 0});

        gpu::pipeline_descriptor descriptor{};
        descriptor.vertex_shader = m_fullscreen_shader;
        descriptor.vertex_buffers.push_back(vertex_layout);
        descriptor.depth.test_enabled = false;
        descriptor.depth.write_enabled = false;
        descriptor.depth.compare = gpu::compare_function::always;
        descriptor.rasterizer.cull = gpu::cull_mode::none;
        descriptor.bind_group_layouts.push_back(m_backdrop_layout);
        descriptor.attachments = {gpu::attachment_formats::single_color(composition_format)};

        descriptor.fragment_shader = m_blur_shader;
        descriptor.blend.enabled = false;
        m_blur_pipeline = gpu.create_pipeline(descriptor);

        // The blurred image over the composition, by the coverage of the panel's rounded rect.
        descriptor.fragment_shader = m_backdrop_shader;
        descriptor.blend = to_blend_state(blend_mode::normal);
        m_backdrop_pipeline = gpu.create_pipeline(descriptor);
        m_backdrop_failed = !m_blur_pipeline.valid() || !m_backdrop_pipeline.valid();
        return !m_backdrop_failed;
    }

    void ui_pass::ensure_backdrop_targets(gpu::texture composition)
    {
        auto& gpu = *m_device;
        const uint32_t width = std::max((m_width + 1) / 2, 1u);
        const uint32_t height = std::max((m_height + 1) / 2, 1u);
        if (m_blur_targets[0].target.valid() && width == m_backdrop_width && height == m_backdrop_height &&
            composition == m_backdrop_source)
        {
            return;
        }
        release_backdrop_targets();
        for (color_target& target : m_blur_targets)
        {
            gpu::render_target_descriptor descriptor{};
            descriptor.color = {{composition_format}};
            descriptor.width = width;
            descriptor.height = height;
            descriptor.with_depth = false;
            target.target = gpu.create_render_target(descriptor);
            target.texture = gpu.render_target_color_texture(target.target);
        }
        const gpu::texture sources[3] = {composition, m_blur_targets[0].texture, m_blur_targets[1].texture};
        for (std::size_t index = 0; index < 3; ++index)
        {
            gpu::bind_group_descriptor descriptor{};
            descriptor.layout = m_backdrop_layout;
            gpu::binding_value texture_slot{};
            texture_slot.binding = 0;
            texture_slot.kind = gpu::binding_kind::texture;
            texture_slot.texture_value = sources[index];
            descriptor.entries.push_back(texture_slot);
            gpu::binding_value constants_slot{};
            constants_slot.binding = 1;
            constants_slot.kind = gpu::binding_kind::uniform_buffer;
            constants_slot.buffer_value = gpu.upload_buffer();
            constants_slot.size = sizeof(backdrop_draw_block);
            descriptor.entries.push_back(constants_slot);
            m_backdrop_groups[index] = gpu.create_bind_group(descriptor);
        }
        m_backdrop_source = composition;
        m_backdrop_width = width;
        m_backdrop_height = height;
    }

    void ui_pass::release_backdrop_targets()
    {
        auto& gpu = *m_device;
        for (gpu::bind_group& group : m_backdrop_groups)
        {
            if (group.valid())
            {
                gpu.destroy(group);
            }
            group = {};
        }
        for (color_target& target : m_blur_targets)
        {
            if (target.target.valid())
            {
                gpu.destroy(target.target);
            }
            target = color_target{};
        }
        m_backdrop_source = {};
        m_backdrop_width = 0;
        m_backdrop_height = 0;
    }

    void ui_pass::record_backdrop_blur(gpu::command_encoder& encoder, const backdrop_step& step)
    {
        // Along x from the composition into the first target, then along y into the second, each over the region
        // the drawn backdrop reads.
        const struct
        {
            const color_target& target;
            gpu::bind_group group;
            uint32_t offset;
        } passes[] = {{m_blur_targets[0], m_backdrop_groups[0], step.horizontal_offset},
                      {m_blur_targets[1], m_backdrop_groups[1], step.vertical_offset}};
        for (const auto& blur : passes)
        {
            gpu::render_pass_descriptor descriptor{};
            descriptor.target = blur.target.target;
            descriptor.color[0].load = gpu::load_op::dont_care;
            descriptor.use_depth = false;
            auto pass_encoder = encoder.begin_render_pass(descriptor);
            pass_encoder->set_scissor(
                step.blur_scissor.x, step.blur_scissor.y, step.blur_scissor.width, step.blur_scissor.height);
            pass_encoder->set_pipeline(m_blur_pipeline);
            pass_encoder->set_bind_group(0, blur.group, {&blur.offset, 1});
            pass_encoder->set_vertex_buffer(0, m_fullscreen_vertices, 0, 0);
            pass_encoder->draw(3);
            pass_encoder->end();
        }
    }

    void ui_pass::record(gpu::command_encoder& encoder, const frame_context& /*ctx*/)
    {
        gpu::render_pass_descriptor descriptor{};
        descriptor.target = m_target;
        // The scene pass already cleared the framebuffer (or there
        // was no camera and we're drawing UI on a fresh black
        // backbuffer); either way the UI overlay is drawn on top
        // without re-clearing the colour, and depth is disabled so
        // the overlay always wins.
        descriptor.color[0].load = gpu::load_op::load;
        descriptor.use_depth = false;

        auto pass_encoder = encoder.begin_render_pass(descriptor);

        ui_draw_recorder::record_state state = m_recorder->begin_state();
        const std::size_t count = m_recorder->draws().size();
        std::size_t next_backdrop = 0;
        for (std::size_t index = 0; index < count; ++index)
        {
            if (next_backdrop < m_backdrops.size() && m_backdrops[next_backdrop].draw == index)
            {
                // What the composition holds behind the panel, blurred outside this render pass, then drawn in
                // its rounded rect over the composition before the panel's quads; every binding is made again.
                const backdrop_step& step = m_backdrops[next_backdrop++];
                pass_encoder->end();
                record_backdrop_blur(encoder, step);
                pass_encoder = encoder.begin_render_pass(descriptor);
                pass_encoder->set_scissor(
                    step.draw_scissor.x, step.draw_scissor.y, step.draw_scissor.width, step.draw_scissor.height);
                pass_encoder->set_pipeline(m_backdrop_pipeline);
                pass_encoder->set_bind_group(0, m_backdrop_groups[2], {&step.draw_offset, 1});
                pass_encoder->set_vertex_buffer(0, m_fullscreen_vertices, 0, 0);
                pass_encoder->draw(3);
                state = m_recorder->begin_state();
                state.scissor = step.draw_scissor;
            }
            m_recorder->record_draw(*pass_encoder, index, state);
        }

        pass_encoder->end();
    }
} // namespace rendering_engine
