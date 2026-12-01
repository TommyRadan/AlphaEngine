// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/passes/ui_pass.hpp>

#include <algorithm>

#include <core/math/mat4.hpp>
#include <rendering_engine/gpu/device.hpp>
#include <rendering_engine/gpu/render_target.hpp>
#include <rendering_engine/materials/material.hpp>
#include <rendering_engine/materials/material_template.hpp>
#include <rendering_engine/materials/ui_material.hpp>
#include <rendering_engine/renderables/draw_data.hpp>
#include <rendering_engine/renderables/draw_state.hpp>

namespace rendering_engine
{
    namespace
    {
        // std140 layout of the UiFrame block (shaders/materials/ui.vert.glsl):
        // mat4 projection at 0, vec4 viewport at 64 (size in pixels, then
        // its reciprocal). 80 bytes.
        struct ui_frame_block
        {
            core::math::mat4 projection;
            float viewport[4];
        };

        static_assert(sizeof(ui_frame_block) == 80, "UiFrame block must be a std140 mat4 and a vec4");
    } // namespace

    ui_pass::ui_pass(gpu::device& device, uint32_t width, uint32_t height)
        : m_device(&device), m_width(width), m_height(height)
    {
        auto& gpu = *m_device;
        m_frame_layout = gpu.create_bind_group_layout(ui_material::frame_layout_descriptor());

        gpu::bind_group_descriptor bind_group_descriptor{};
        bind_group_descriptor.layout = m_frame_layout;
        gpu::binding_value frame_slot{};
        frame_slot.binding = ui_material::frame_binding;
        frame_slot.kind = gpu::binding_kind::uniform_buffer;
        frame_slot.buffer_value = gpu.upload_buffer();
        frame_slot.size = sizeof(ui_frame_block);
        bind_group_descriptor.entries.push_back(frame_slot);
        m_frame_bind_group = gpu.create_bind_group(bind_group_descriptor);
    }

    ui_pass::~ui_pass()
    {
        auto& gpu = *m_device;
        if (m_frame_bind_group.valid())
        {
            gpu.destroy(m_frame_bind_group);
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

    void ui_pass::write_frame_block()
    {
        // A degenerate drawable never reaches here through resize; the
        // construction-time size is clamped so the reciprocal stays finite.
        const float width = static_cast<float>(std::max<uint32_t>(m_width, 1));
        const float height = static_cast<float>(std::max<uint32_t>(m_height, 1));

        // Left 0, right width; bottom height, top 0: pixel rows grow
        // downwards and land on the engine's y-up clip space, which every
        // target renders through (gpu/coordinate_convention.hpp).
        ui_frame_block block{};
        block.projection = core::math::ortho(0.0f, width, height, 0.0f, -1.0f, 1.0f);
        block.viewport[0] = width;
        block.viewport[1] = height;
        block.viewport[2] = 1.0f / width;
        block.viewport[3] = 1.0f / height;
        m_frame_offset = gpu::upload(*m_device, &block, sizeof(block)).dynamic_offset();
    }

    void ui_pass::prepare(const frame_context& ctx)
    {
        // Inside the frame bracket, where the upload allocator hands out
        // this frame's slices.
        write_frame_block();

        m_target = ctx.resources->get(frame_resources::swapchain);
        // Kept in paint order, unsorted: an element created later paints
        // over the ones before it whatever material each draws with, and
        // only adjacent draws that share a pipeline and a material instance
        // share binds (see @ref record).
        m_items.assign(ctx.ui_draws.begin(), ctx.ui_draws.end());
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

        draw_state_tracker tracker;
        gpu::bind_group bound_draw_group{};
        // The pass begins with the scissor over the whole target.
        const ui_scissor whole = full_scissor(m_width, m_height);
        ui_scissor scissor = whole;
        for (const ui_draw& draw : m_items)
        {
            const ui_scissor wanted = draw.clip ? resolve_scissor(*draw.clip, m_width, m_height) : whole;
            if (wanted.empty())
            {
                continue;
            }
            if (wanted != scissor)
            {
                pass_encoder->set_scissor(wanted.x, wanted.y, wanted.width, wanted.height);
                scissor = wanted;
            }

            const draw_item& item = draw.item;
            const gpu::pipeline pipeline = item.mat->pipeline();
            const draw_state_change change = tracker.advance(pipeline.id, item.mat);
            if (change.pipeline)
            {
                pass_encoder->set_pipeline(pipeline);
                bound_draw_group = {};
                // Every pipeline built on the ui template reads the
                // UiFrame group at slot 0; a material with some other
                // per-frame layout gets nothing bound there by this pass.
                if (item.mat->get_template().descriptor().frame_layout == m_frame_layout)
                {
                    pass_encoder->set_bind_group(0, m_frame_bind_group, {&m_frame_offset, 1});
                }
            }
            if (change.material && item.mat->per_material_bind_group().valid())
            {
                pass_encoder->set_bind_group(item.mat->per_material_slot(), item.mat->per_material_bind_group());
            }

            // The per-draw group bound, as in the scene pass: a quad group's
            // texture group here; a draw without one records nothing.
            bind_per_draw(*pass_encoder, item, item.mat->per_draw_slot(), bound_draw_group);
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
