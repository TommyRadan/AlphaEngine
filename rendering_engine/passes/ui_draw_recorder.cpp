// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/passes/ui_draw_recorder.hpp>

#include <algorithm>

#include <core/math/mat4.hpp>
#include <rendering_engine/gpu/buffer.hpp>
#include <rendering_engine/gpu/command_encoder.hpp>
#include <rendering_engine/gpu/device.hpp>
#include <rendering_engine/materials/material.hpp>
#include <rendering_engine/materials/material_template.hpp>
#include <rendering_engine/materials/ui_material.hpp>
#include <rendering_engine/renderables/draw_data.hpp>

namespace rendering_engine
{
    namespace
    {
        // std140 layout of the UiFrame block (shaders/materials/ui.hlsl):
        // mat4 projection at 0, vec4 viewport at 64 (size in pixels, then
        // its reciprocal), the mask's rect at 80 (its corners in pixels)
        // and its parameters at 96 (the corner radius, 1 for a mask or 0,
        // 1 for an image or 0, 1 for a target that takes linear colour or 0). 112 bytes.
        struct ui_frame_block
        {
            core::math::mat4 projection;
            float viewport[4];
            float mask_rect[4];
            float mask_params[4];
        };

        static_assert(sizeof(ui_frame_block) == 112, "UiFrame block must be a std140 mat4 and three vec4s");
    } // namespace

    ui_draw_recorder::ui_draw_recorder(gpu::device& device, gpu::bind_group_layout frame_layout)
        : m_device(&device), m_frame_layout(frame_layout)
    {
        // A linear white texel, clamped: a mask with no image keeps every pixel its rect does.
        gpu::texture_descriptor white{};
        white.dimension = gpu::texture_dimension::d2;
        white.format = gpu::texture_format::rgba8_unorm;
        white.width = 1;
        white.height = 1;
        white.address_u = gpu::address_mode::clamp_edge;
        white.address_v = gpu::address_mode::clamp_edge;
        white.address_w = gpu::address_mode::clamp_edge;
        m_white_mask = device.create_texture(white);
        const uint8_t texel[4] = {255, 255, 255, 255};
        device.write_texture(m_white_mask, texel, sizeof(texel));
        m_frame_bind_group = frame_group_for(gpu::texture{});
    }

    ui_draw_recorder::~ui_draw_recorder()
    {
        auto& gpu = *m_device;
        if (m_frame_bind_group.valid())
        {
            gpu.destroy(m_frame_bind_group);
        }
        for (const mask_group& entry : m_mask_groups)
        {
            gpu.destroy(entry.group);
        }
        if (m_white_mask.valid())
        {
            gpu.destroy(m_white_mask);
        }
    }

    gpu::bind_group ui_draw_recorder::frame_group_for(gpu::texture image)
    {
        if (!image.valid() && m_frame_bind_group.valid())
        {
            return m_frame_bind_group;
        }
        for (mask_group& entry : m_mask_groups)
        {
            if (entry.image == image)
            {
                entry.used = true;
                return entry.group;
            }
        }
        auto& gpu = *m_device;
        gpu::bind_group_descriptor bind_group_descriptor{};
        bind_group_descriptor.layout = m_frame_layout;
        gpu::binding_value frame_slot{};
        frame_slot.binding = ui_material::frame_binding;
        frame_slot.kind = gpu::binding_kind::uniform_buffer;
        frame_slot.buffer_value = gpu.upload_buffer();
        frame_slot.size = sizeof(ui_frame_block);
        bind_group_descriptor.entries.push_back(frame_slot);
        gpu::binding_value mask_slot{};
        mask_slot.binding = ui_material::mask_binding;
        mask_slot.kind = gpu::binding_kind::texture;
        mask_slot.texture_value = image.valid() ? image : m_white_mask;
        bind_group_descriptor.entries.push_back(mask_slot);
        const gpu::bind_group group = gpu.create_bind_group(bind_group_descriptor);
        if (image.valid())
        {
            m_mask_groups.push_back(mask_group{image, group, true});
        }
        return group;
    }

    void ui_draw_recorder::begin_frame()
    {
        for (mask_group& entry : m_mask_groups)
        {
            entry.used = false;
        }
    }

    void ui_draw_recorder::end_frame()
    {
        std::erase_if(m_mask_groups,
                      [this](const mask_group& entry)
                      {
                          if (!entry.used)
                          {
                              m_device->destroy(entry.group);
                          }
                          return !entry.used;
                      });
    }

    uint32_t ui_draw_recorder::write_frame_block(const ui_mask* mask) const
    {
        // A degenerate target is clamped so the reciprocal stays finite.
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
        if (mask != nullptr)
        {
            const core::math::vec2 size{width, height};
            const core::math::vec2 low = mask->rect.resolved_min(size);
            const core::math::vec2 high = mask->rect.resolved_max(size);
            block.mask_rect[0] = low.x;
            block.mask_rect[1] = low.y;
            block.mask_rect[2] = high.x;
            block.mask_rect[3] = high.y;
            block.mask_params[0] = mask->radius;
            block.mask_params[1] = 1.0f;
            block.mask_params[2] = mask->image.valid() ? 1.0f : 0.0f;
        }
        block.mask_params[3] = m_linear_output ? 1.0f : 0.0f;
        return static_cast<uint32_t>(gpu::upload(*m_device, &block, sizeof(block)).dynamic_offset());
    }

    void ui_draw_recorder::prepare(std::span<const ui_draw> draws, uint32_t width, uint32_t height, bool linear_output)
    {
        m_width = width;
        m_height = height;
        m_linear_output = linear_output;
        // Kept in paint order, unsorted: an element created later paints
        // over the ones before it whatever material each draws with, and
        // only adjacent draws that share a pipeline and a material instance
        // share binds (see @ref record_draw).
        m_items.assign(draws.begin(), draws.end());

        // Each run of draws under one mask shares a block; a draw with none takes the target's.
        const uint32_t frame_offset = write_frame_block(nullptr);
        m_draw_groups.assign(m_items.size(), m_frame_bind_group);
        m_draw_offsets.assign(m_items.size(), frame_offset);
        const ui_mask* previous = nullptr;
        for (std::size_t index = 0; index < m_items.size(); ++index)
        {
            const std::optional<ui_mask>& mask = m_items[index].mask;
            if (!mask)
            {
                previous = nullptr;
                continue;
            }
            if (previous != nullptr && *previous == *mask)
            {
                m_draw_groups[index] = m_draw_groups[index - 1];
                m_draw_offsets[index] = m_draw_offsets[index - 1];
                continue;
            }
            m_draw_groups[index] = frame_group_for(mask->image);
            m_draw_offsets[index] = write_frame_block(&*mask);
            previous = &*mask;
        }
    }

    ui_draw_recorder::record_state ui_draw_recorder::begin_state() const
    {
        record_state state;
        state.scissor = full_scissor(m_width, m_height);
        return state;
    }

    void ui_draw_recorder::record_draw(gpu::render_pass_encoder& pass, std::size_t index, record_state& state) const
    {
        const ui_draw& draw = m_items[index];
        const ui_scissor wanted =
            draw.clip ? resolve_scissor(*draw.clip, m_width, m_height) : full_scissor(m_width, m_height);
        if (wanted.empty())
        {
            return;
        }
        if (wanted != state.scissor)
        {
            pass.set_scissor(wanted.x, wanted.y, wanted.width, wanted.height);
            state.scissor = wanted;
        }

        const draw_item& item = draw.item;
        const gpu::pipeline pipeline = item.mat->pipeline();
        const draw_state_change change = state.tracker.advance(pipeline.id, item.mat);
        if (change.pipeline)
        {
            pass.set_pipeline(pipeline);
            state.draw_group = {};
            // Every pipeline built on the ui template reads the UiFrame
            // group at slot 0; a material with some other per-frame layout
            // gets nothing bound there.
            state.frame_layout_bound = item.mat->get_template().descriptor().frame_layout == m_frame_layout;
            state.frame_group = {};
        }
        if (state.frame_layout_bound &&
            (state.frame_group != m_draw_groups[index] || state.frame_offset != m_draw_offsets[index]))
        {
            state.frame_group = m_draw_groups[index];
            state.frame_offset = m_draw_offsets[index];
            pass.set_bind_group(0, state.frame_group, {&state.frame_offset, 1});
        }
        if (change.material)
        {
            item.mat->bind_groups(pass);
        }

        // The per-draw group bound, as in the scene pass: a quad group's
        // texture group here; a draw without one records nothing.
        bind_per_draw(pass, item, item.mat->per_draw_slot(), state.draw_group);
        pass.set_vertex_buffer(0, item.vertex_buffer, 0, item.vertex_stride);
        if (item.index_buffer.valid())
        {
            pass.set_index_buffer(item.index_buffer, item.index_format);
            pass.draw_indexed(item.index_count, item.instance_count, item.first_index, item.vertex_offset);
        }
        else
        {
            pass.draw(item.vertex_count, item.instance_count, static_cast<uint32_t>(item.vertex_offset));
        }
    }
} // namespace rendering_engine
