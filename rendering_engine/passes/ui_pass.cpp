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
#include <rendering_engine/renderables/draw_data.hpp>
#include <rendering_engine/renderables/draw_state.hpp>

namespace rendering_engine
{
    namespace
    {
        // std140 layout of the UiFrame block (shaders/materials/ui.hlsl):
        // mat4 projection at 0, vec4 viewport at 64 (size in pixels, then
        // its reciprocal), the mask's rect at 80 (its corners in pixels)
        // and its parameters at 96 (the corner radius, 1 for a mask or 0,
        // 1 for an image or 0). 112 bytes.
        struct ui_frame_block
        {
            core::math::mat4 projection;
            float viewport[4];
            float mask_rect[4];
            float mask_params[4];
        };

        static_assert(sizeof(ui_frame_block) == 112, "UiFrame block must be a std140 mat4 and three vec4s");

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
        auto& gpu = *m_device;
        m_frame_layout = gpu.create_bind_group_layout(ui_material::frame_layout_descriptor());

        // A linear white texel, clamped: a mask with no image keeps every pixel its rect does.
        gpu::texture_descriptor white{};
        white.dimension = gpu::texture_dimension::d2;
        white.format = gpu::texture_format::rgba8_unorm;
        white.width = 1;
        white.height = 1;
        white.address_u = gpu::address_mode::clamp_edge;
        white.address_v = gpu::address_mode::clamp_edge;
        white.address_w = gpu::address_mode::clamp_edge;
        m_white_mask = gpu.create_texture(white);
        const uint8_t texel[4] = {255, 255, 255, 255};
        gpu.write_texture(m_white_mask, texel, sizeof(texel));
        m_frame_bind_group = frame_group_for(gpu::texture{});
    }

    gpu::bind_group ui_pass::frame_group_for(gpu::texture image)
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

    ui_pass::~ui_pass()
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

    uint32_t ui_pass::write_frame_block(const ui_mask* mask)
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
        return static_cast<uint32_t>(gpu::upload(*m_device, &block, sizeof(block)).dynamic_offset());
    }

    void ui_pass::prepare(const frame_context& ctx)
    {
        // Inside the frame bracket, where the upload allocator hands out
        // this frame's slices.
        m_frame_offset = write_frame_block(nullptr);

        m_target = ctx.resources->get(frame_resources::composition).target;
        // Kept in paint order, unsorted: an element created later paints
        // over the ones before it whatever material each draws with, and
        // only adjacent draws that share a pipeline and a material instance
        // share binds (see @ref record).
        m_items.assign(ctx.ui_draws.begin(), ctx.ui_draws.end());

        // Each run of draws under one mask shares a block; a draw with none takes the frame's.
        for (mask_group& entry : m_mask_groups)
        {
            entry.used = false;
        }
        m_draw_groups.assign(m_items.size(), m_frame_bind_group);
        m_draw_offsets.assign(m_items.size(), m_frame_offset);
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
        // The groups of images no draw cut to this frame go.
        std::erase_if(m_mask_groups,
                      [this](const mask_group& entry)
                      {
                          if (!entry.used)
                          {
                              m_device->destroy(entry.group);
                          }
                          return !entry.used;
                      });

        // Each draw that carries a panel's backdrop: the blur's constants and regions, while the composition is a
        // texture the blur can read (the renderer composes off the swapchain while a backdrop is drawn).
        m_backdrops.clear();
        const gpu::texture composition = ctx.resources->get(frame_resources::composition).texture;
        bool any = false;
        for (const ui_draw& draw : m_items)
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
        for (std::size_t index = 0; index < m_items.size(); ++index)
        {
            const ui_draw& draw = m_items[index];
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

        draw_state_tracker tracker;
        gpu::bind_group bound_draw_group{};
        // The per-frame group and offset bound at slot 0, rebound when a draw's mask differs.
        gpu::bind_group bound_frame_group{};
        uint32_t bound_frame_offset = 0;
        bool frame_layout_bound = false;
        // The pass begins with the scissor over the whole target.
        const ui_scissor whole = full_scissor(m_width, m_height);
        ui_scissor scissor = whole;
        std::size_t next_backdrop = 0;
        for (std::size_t index = 0; index < m_items.size(); ++index)
        {
            const ui_draw& draw = m_items[index];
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
                scissor = step.draw_scissor;
                tracker = draw_state_tracker{};
                bound_draw_group = {};
                bound_frame_group = {};
                frame_layout_bound = false;
            }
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
                frame_layout_bound = item.mat->get_template().descriptor().frame_layout == m_frame_layout;
                bound_frame_group = {};
            }
            if (frame_layout_bound &&
                (bound_frame_group != m_draw_groups[index] || bound_frame_offset != m_draw_offsets[index]))
            {
                bound_frame_group = m_draw_groups[index];
                bound_frame_offset = m_draw_offsets[index];
                pass_encoder->set_bind_group(0, bound_frame_group, {&bound_frame_offset, 1});
            }
            if (change.material)
            {
                item.mat->bind_groups(*pass_encoder);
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
