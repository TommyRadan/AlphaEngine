// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#define LOG_CATEGORY "vt"

#include <rendering_engine/passes/virtual_texture_feedback_pass.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>

#include <core/log.hpp>
#include <core/math/mat4.hpp>
#include <core/math/vec4.hpp>
#include <core/profiler.hpp>
#include <rendering_engine/gpu/command_encoder.hpp>
#include <rendering_engine/gpu/device.hpp>
#include <rendering_engine/gpu/shader_hot_reload.hpp>
#include <rendering_engine/mesh_draws.hpp>
#include <rendering_engine/render_proxies.hpp>
#include <rendering_engine/renderables/draw_data.hpp>
#include <rendering_engine/resources/virtual_texture.hpp>
#include <rendering_engine/view_depth.hpp>

namespace rendering_engine
{
    namespace
    {
        constexpr gpu::texture_format feedback_format = gpu::texture_format::rgba8_unorm;
        constexpr gpu::texture_format feedback_depth = gpu::texture_format::depth32_float;
        constexpr uint32_t view_binding = 0;
        // The offset of the first texture coordinate in every vertex format
        // that has one: right after the float3 position.
        constexpr uint32_t uv_offset = 12;
        constexpr uint32_t min_vertex_stride = 20;

        // The view block of the feedback shader (std140).
        struct feedback_view
        {
            core::math::mat4 view_projection{};
            core::math::vec4 jitter{};
        };

        // The push constants of the feedback shader.
        struct feedback_push
        {
            uint32_t draw_index{0};
            uint32_t texture{0};
            float lod_offset{0.0f};
            uint32_t padding{0};
            core::math::vec4 layout{};
            core::math::vec4 pages{};
        };
        static_assert(sizeof(feedback_push) == 48);
        static_assert(sizeof(feedback_push) <= gpu::min_push_constants_size);

        constexpr gpu::shader_stages push_stages = gpu::shader_stages_vertex | gpu::shader_stages_fragment;

        // The sub-pixel offset of frame @p frame's feedback, in feedback
        // pixels: a 4x4 grid visited in an order that spreads consecutive
        // frames apart.
        core::math::vec4 feedback_jitter(uint64_t frame, uint32_t width, uint32_t height)
        {
            static constexpr uint32_t order[16] = {0, 10, 2, 8, 5, 15, 7, 13, 1, 11, 3, 9, 4, 14, 6, 12};
            const uint32_t cell = order[frame % 16];
            const uint32_t column = cell % 4;
            const uint32_t row = cell / 4;
            const float x = (static_cast<float>(column) + 0.5f) / 4.0f - 0.5f;
            const float y = (static_cast<float>(row) + 0.5f) / 4.0f - 0.5f;
            return {2.0f * x / static_cast<float>(width), 2.0f * y / static_cast<float>(height), 0.0f, 0.0f};
        }
    } // namespace

    virtual_texture_feedback_pass::virtual_texture_feedback_pass(gpu::device& device, virtual_texture_system& system)
        : m_device{&device}, m_system{&system}
    {
    }

    virtual_texture_feedback_pass::~virtual_texture_feedback_pass()
    {
        release_target();
        for (readback_slot& slot : m_readback)
        {
            if (slot.buffer.valid())
            {
                m_device->destroy(slot.buffer);
            }
        }
        if (m_pipeline.valid())
        {
            m_device->destroy(m_pipeline);
        }
        if (m_view_group.valid())
        {
            m_device->destroy(m_view_group);
        }
        if (m_view_layout.valid())
        {
            m_device->destroy(m_view_layout);
        }
        if (m_draw_layout.valid())
        {
            m_device->destroy(m_draw_layout);
        }
        if (m_vertex.valid())
        {
            m_device->destroy(m_vertex);
        }
        if (m_fragment.valid())
        {
            m_device->destroy(m_fragment);
        }
    }

    bool virtual_texture_feedback_pass::ensure_pipeline()
    {
        if (m_pipeline.valid())
        {
            return true;
        }
        if (m_pipeline_failed)
        {
            return false;
        }
        gpu::device& gpu = *m_device;
        m_pipeline_failed = true;
        m_vertex =
            gpu::create_library_shader_module(gpu, "passes/virtual_texture_feedback.hlsl", gpu::shader_stage::vertex);
        m_fragment =
            gpu::create_library_shader_module(gpu, "passes/virtual_texture_feedback.hlsl", gpu::shader_stage::fragment);
        if (!m_vertex.valid() || !m_fragment.valid())
        {
            LOG_ERR("virtual texture feedback: its shaders could not be built; virtual textures get no feedback");
            return false;
        }

        gpu::bind_group_layout_entry view_entry{view_binding, gpu::binding_kind::uniform_buffer};
        view_entry.has_dynamic_offset = true;
        view_entry.stages = gpu::shader_stages_vertex;
        gpu::bind_group_layout_descriptor view_layout{};
        view_layout.entries.push_back(view_entry);
        m_view_layout = gpu.create_bind_group_layout(view_layout);
        m_draw_layout = gpu.create_bind_group_layout(draw_data_layout_descriptor());

        gpu::bind_group_descriptor view_group{};
        view_group.layout = m_view_layout;
        gpu::binding_value view_slot{};
        view_slot.binding = view_binding;
        view_slot.kind = gpu::binding_kind::uniform_buffer;
        view_slot.buffer_value = gpu.upload_buffer();
        view_slot.size = sizeof(feedback_view);
        view_group.entries.push_back(view_slot);
        m_view_group = gpu.create_bind_group(view_group);

        gpu::vertex_buffer_layout vertices{};
        vertices.stride = 0;
        vertices.attributes.push_back({0, 3, gpu::scalar_type::float32, 0});
        vertices.attributes.push_back({1, 2, gpu::scalar_type::float32, uv_offset});

        gpu::pipeline_descriptor descriptor{};
        descriptor.vertex_shader = m_vertex;
        descriptor.fragment_shader = m_fragment;
        descriptor.vertex_buffers.push_back(vertices);
        descriptor.depth.test_enabled = true;
        descriptor.depth.write_enabled = true;
        descriptor.depth.compare = view_depth_compare;
        descriptor.blend.enabled = false;
        descriptor.rasterizer.cull = gpu::cull_mode::none;
        descriptor.rasterizer.front = gpu::front_face::counter_clockwise;
        descriptor.rasterizer.polygon = gpu::polygon_mode::fill;
        descriptor.bind_group_layouts.push_back(m_view_layout);
        descriptor.bind_group_layouts.push_back(m_draw_layout);
        descriptor.push_constant_ranges.push_back({push_stages, 0, static_cast<uint32_t>(sizeof(feedback_push))});
        descriptor.attachments = {gpu::attachment_formats::single_color(feedback_format, true, feedback_depth)};
        m_pipeline = gpu.create_pipeline(descriptor);
        if (!m_pipeline.valid())
        {
            LOG_ERR("virtual texture feedback: its pipeline could not be built; virtual textures get no feedback");
            return false;
        }
        m_pipeline_failed = false;
        return true;
    }

    void virtual_texture_feedback_pass::release_target()
    {
        if (m_target.valid())
        {
            m_device->destroy(m_target);
            m_target = {};
        }
        if (m_color.valid())
        {
            m_device->destroy(m_color);
            m_color = {};
        }
        m_width = 0;
        m_height = 0;
    }

    bool virtual_texture_feedback_pass::ensure_target(uint32_t width, uint32_t height)
    {
        if (m_target.valid() && width == m_width && height == m_height)
        {
            return true;
        }
        release_target();
        gpu::texture_descriptor color{};
        color.format = feedback_format;
        color.width = width;
        color.height = height;
        color.usage = gpu::texture_usage_render_attachment | gpu::texture_usage_copy_src | gpu::texture_usage_sampled;
        m_color = m_device->create_texture(color);
        if (!m_color.valid())
        {
            return false;
        }
        m_device->set_debug_name(m_color, "virtual texture feedback");
        gpu::render_target_descriptor target =
            gpu::render_target_descriptor::single_color(feedback_format, width, height, true, feedback_depth);
        target.color[0].texture = m_color;
        m_target = m_device->create_render_target(target);
        if (!m_target.valid())
        {
            release_target();
            return false;
        }
        m_device->set_debug_name(m_target, "virtual texture feedback");
        m_width = width;
        m_height = height;
        return true;
    }

    void virtual_texture_feedback_pass::prepare(const frame_context& ctx)
    {
        m_active = false;
        if (!ctx.primary_view)
        {
            return;
        }
        gpu::device& gpu = *m_device;
        if (m_readback.size() < gpu.frames_in_flight())
        {
            m_readback.resize(gpu.frames_in_flight());
        }

        // Once a frame: hand the system what this slot's last frame read
        // back, which the device has waited for, and run its update.
        if (ctx.frame_index != m_updated_frame)
        {
            m_updated_frame = ctx.frame_index;
            readback_slot& slot = m_readback[gpu.frame_slot()];
            m_texels.clear();
            if (slot.written)
            {
                m_texels.resize(std::size_t{slot.width} * slot.height);
                if (!gpu.read_buffer(slot.buffer, m_texels.data(), m_texels.size() * sizeof(uint32_t)))
                {
                    m_texels.clear();
                }
                slot.written = false;
            }
            m_system->update(m_texels, ctx.frame_index);
        }

        if (ctx.active_camera == nullptr || !m_system->any() || ctx.viewport_width == 0 || ctx.viewport_height == 0)
        {
            return;
        }
        const uint32_t divisor =
            std::clamp(m_system->settings().feedback_divisor, 1u, virtual_texturing_settings::max_feedback_divisor);
        const uint32_t width = std::max((ctx.viewport_width + divisor - 1) / divisor, 1u);
        const uint32_t height = std::max((ctx.viewport_height + divisor - 1) / divisor, 1u);
        m_active = ensure_pipeline() && ensure_target(width, height);
    }

    void virtual_texture_feedback_pass::record(gpu::command_encoder& encoder, const frame_context& ctx)
    {
        if (!m_active || ctx.active_camera == nullptr)
        {
            return;
        }
        PROFILE_SCOPE("virtual texture feedback");
        gpu::device& gpu = *m_device;
        const camera_proxy& camera = *ctx.active_camera;

        const gpu::upload_allocation view = gpu.allocate_upload(sizeof(feedback_view));
        if (!view.valid())
        {
            return;
        }
        feedback_view block{};
        block.view_projection = camera.projection * camera.view;
        block.jitter = feedback_jitter(ctx.frame_index, m_width, m_height);
        std::memcpy(view.data, &block, sizeof(block));

        const uint32_t divisor = std::max(m_system->settings().feedback_divisor, 1u);
        const float lod_offset = std::log2(static_cast<float>(divisor));

        gpu::render_pass_descriptor pass{};
        pass.target = m_target;
        pass.color[0].load = gpu::load_op::clear;
        pass.color[0].clear_color = {0.0f, 0.0f, 0.0f, 0.0f};
        pass.depth.load = gpu::load_op::clear;
        pass.depth.clear_depth = view_depth_far;
        std::unique_ptr<gpu::render_pass_encoder> render = encoder.begin_render_pass(pass);
        render->set_pipeline(m_pipeline);
        const uint32_t offset = view.dynamic_offset();
        render->set_bind_group(0, m_view_group, std::span<const uint32_t>{&offset, 1});

        m_materials.clear();
        gpu::bind_group bound{};
        for (const mesh_draw& draw : ctx.scene_draws)
        {
            const draw_item& item = draw.item;
            if (!draw.drawable || (draw.layer_mask & camera.culling_mask) == 0 || item.mat == nullptr ||
                item.indirect_buffer.valid() || item.instance_buffer.valid() ||
                item.vertex_stride < min_vertex_stride || !item.per_draw_bind_group.valid() ||
                item.draw_index == std::numeric_limits<uint32_t>::max())
            {
                continue;
            }
            const auto [found, inserted] = m_materials.try_emplace(item.mat, nullptr);
            if (inserted)
            {
                found->second = m_system->find(*item.mat);
            }
            const virtual_texture* texture = found->second;
            if (texture == nullptr || !texture->id().has_value())
            {
                continue;
            }
            if (item.per_draw_bind_group != bound)
            {
                render->set_bind_group(1, item.per_draw_bind_group);
                bound = item.per_draw_bind_group;
            }
            feedback_push push{};
            push.draw_index = item.draw_index;
            push.texture = *texture->id();
            push.lod_offset = lod_offset;
            push.layout = texture->layout_vector();
            push.pages = texture->pages_vector();
            render->push_constants(push_stages, 0, sizeof(push), &push);
            render->set_vertex_buffer(0, item.vertex_buffer, 0, item.vertex_stride);
            if (item.index_buffer.valid())
            {
                render->set_index_buffer(item.index_buffer, item.index_format);
                render->draw_indexed(item.index_count, 1, item.first_index, item.vertex_offset, 0);
            }
            else
            {
                render->draw(item.vertex_count, 1, static_cast<uint32_t>(std::max(item.vertex_offset, 0)), 0);
            }
        }
        render->end();

        // Copy the feedback into this frame slot's read-back buffer, which
        // the frame that next has the slot reads.
        readback_slot& slot = m_readback[gpu.frame_slot()];
        const std::size_t bytes = std::size_t{m_width} * m_height * sizeof(uint32_t);
        if (!slot.buffer.valid() || slot.capacity < bytes)
        {
            if (slot.buffer.valid())
            {
                gpu.destroy(slot.buffer);
            }
            gpu::buffer_descriptor descriptor{};
            descriptor.size = bytes;
            descriptor.usage = gpu::buffer_usage_copy_dst;
            descriptor.hint = gpu::buffer_usage_hint::stream_data;
            slot.buffer = gpu.create_buffer(descriptor);
            slot.capacity = slot.buffer.valid() ? bytes : 0;
            gpu.set_debug_name(slot.buffer, "virtual texture feedback readback");
        }
        if (!slot.buffer.valid())
        {
            return;
        }
        gpu::texture_copy_region region{};
        region.width = m_width;
        region.height = m_height;
        encoder.copy_texture_to_buffer(m_color, region, slot.buffer, 0);
        slot.width = m_width;
        slot.height = m_height;
        slot.written = true;
    }
} // namespace rendering_engine
