// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/passes/instance_culling.hpp>

#include <algorithm>
#include <cstddef>

#include <core/log.hpp>
#include <core/math/frustum.hpp>
#include <rendering_engine/gpu/bind_group.hpp>
#include <rendering_engine/gpu/buffer.hpp>
#include <rendering_engine/gpu/command_encoder.hpp>
#include <rendering_engine/gpu/device.hpp>
#include <rendering_engine/gpu/pipeline.hpp>
#include <rendering_engine/gpu/shader.hpp>
#include <rendering_engine/gpu/shader_bindings.hpp>
#include <rendering_engine/gpu/shader_compiler.hpp>
#include <rendering_engine/mesh_proxy.hpp>
#include <rendering_engine/render_feature_plan.hpp>
#include <rendering_engine/renderables/draw_item.hpp>

namespace
{
    namespace gpu = rendering_engine::gpu;

    // Bytes of one indexed-indirect record (VkDrawIndexedIndirectCommand).
    constexpr std::size_t args_size = 20;

    // Frames a draw record's streams outlive its last use, so a draw that
    // leaves the view for a moment does not reallocate when it comes back.
    constexpr uint64_t idle_frames = 240;

    gpu::binding_value buffer_slot(uint32_t binding, gpu::binding_kind kind, gpu::buffer buffer, std::size_t size = 0)
    {
        gpu::binding_value value{};
        value.binding = binding;
        value.kind = kind;
        value.buffer_value = buffer;
        value.size = size;
        return value;
    }
} // namespace

namespace rendering_engine
{
    std::optional<std::array<uint32_t, 4>> instance_cull_layout(uint32_t stride) noexcept
    {
        constexpr auto vec4_size = static_cast<uint32_t>(sizeof(core::math::vec4));
        if (stride == sizeof(mesh_instance))
        {
            return std::array<uint32_t, 4>{stride / vec4_size, 0, 0, 0};
        }
        if (stride == animated_instance_stride)
        {
            // The animation's box follows the record's matrix, tint and two
            // clips.
            constexpr auto bounds = static_cast<uint32_t>(
                (sizeof(mesh_instance) + offsetof(instance_animation, bounds_min)) / sizeof(core::math::vec4));
            return std::array<uint32_t, 4>{stride / vec4_size, bounds, 0, 0};
        }
        return std::nullopt;
    }

    instance_culling::instance_culling(gpu::device& device) : m_device(&device)
    {
        auto& gpu = *m_device;
        if (!plan_render_features(gpu).runs(render_feature::gpu_culling))
        {
            return;
        }
        gpu::shader_module_descriptor shader{};
        shader.stage = gpu::shader_stage::compute;
        shader.code = gpu::compile_library_shader(
            "passes/instance_cull.hlsl", gpu::shader_stage::compute, {}, gpu.shader_code_target());
        m_shader = gpu.create_shader_module(shader);

        const auto entry = [](uint32_t binding, gpu::binding_kind kind)
        {
            gpu::bind_group_layout_entry value{binding, kind};
            value.stages = gpu::shader_stages_compute;
            return value;
        };
        gpu::bind_group_layout_descriptor layout{};
        auto params = entry(gpu::shader_bindings::instance_cull_params, gpu::binding_kind::uniform_buffer);
        params.has_dynamic_offset = true;
        layout.entries.push_back(params);
        for (const uint32_t binding : {gpu::shader_bindings::instance_cull_source,
                                       gpu::shader_bindings::instance_cull_kept,
                                       gpu::shader_bindings::instance_cull_args})
        {
            layout.entries.push_back(entry(binding, gpu::binding_kind::storage_buffer));
        }
        m_layout = gpu.create_bind_group_layout(layout);

        gpu::compute_pipeline_descriptor pipeline{};
        pipeline.bind_group_layouts.push_back(m_layout);
        pipeline.compute_shader = m_shader;
        m_pipeline = gpu.create_compute_pipeline(pipeline);
    }

    instance_culling::~instance_culling()
    {
        for (auto& [record, draw] : m_entries)
        {
            release(draw);
        }
        auto& gpu = *m_device;
        for (readback_slot& slot : m_readback)
        {
            if (slot.buffer.valid())
            {
                gpu.destroy(slot.buffer);
            }
        }
        if (m_pipeline.valid())
        {
            gpu.destroy(m_pipeline);
        }
        if (m_layout.valid())
        {
            gpu.destroy(m_layout);
        }
        if (m_shader.valid())
        {
            gpu.destroy(m_shader);
        }
    }

    void instance_culling::release(entry& draw)
    {
        auto& gpu = *m_device;
        if (draw.group.valid())
        {
            gpu.destroy(draw.group);
            draw.group = {};
        }
        for (gpu::buffer* buffer : {&draw.kept, &draw.args})
        {
            if (buffer->valid())
            {
                gpu.destroy(*buffer);
                *buffer = {};
            }
        }
        draw.capacity = 0;
    }

    void instance_culling::begin(const core::math::mat4& view_projection, const core::math::vec3& camera)
    {
        ++m_frame;
        m_frame_records.clear();
        m_frame_animated.clear();
        m_frame_draws = 0;
        m_frame_tested = 0;
        m_frame_animated_tested = 0;
        m_camera = camera;

        // The frame that last used this slot has finished (the device
        // waited for it when it began this frame): its kept counts, the
        // second word of each indirect record it copied, are back.
        auto& gpu = *m_device;
        if (m_readback.size() < gpu.frames_in_flight())
        {
            m_readback.resize(gpu.frames_in_flight());
        }
        readback_slot& slot = m_readback[gpu.frame_slot()];
        if (slot.buffer.valid() && slot.draws != 0)
        {
            constexpr std::size_t words = args_size / sizeof(uint32_t);
            m_readback_scratch.assign(static_cast<std::size_t>(slot.draws) * words, 0);
            if (gpu.read_buffer(slot.buffer, m_readback_scratch.data(), m_readback_scratch.size() * sizeof(uint32_t)))
            {
                uint32_t kept = 0;
                uint32_t animated_kept = 0;
                for (std::size_t draw = 0; draw < slot.draws; ++draw)
                {
                    const uint32_t draw_kept = m_readback_scratch[draw * words + 1];
                    kept += draw_kept;
                    if (draw < slot.animated.size() && slot.animated[draw] != 0)
                    {
                        animated_kept += draw_kept;
                    }
                }
                m_last_tested = slot.tested;
                m_last_kept = std::min(kept, slot.tested);
                m_last_animated_tested = slot.animated_tested;
                m_last_animated_kept = std::min(animated_kept, slot.animated_tested);
            }
        }
        slot.draws = 0;
        slot.tested = 0;
        slot.animated.clear();
        slot.animated_tested = 0;

        const core::math::frustum frustum = core::math::frustum::from_view_projection(view_projection);
        for (std::size_t plane = 0; plane < m_planes.size(); ++plane)
        {
            m_planes[plane] = frustum.planes[plane];
        }
        for (auto it = m_entries.begin(); it != m_entries.end();)
        {
            if (m_frame - it->second.last_frame > idle_frames)
            {
                release(it->second);
                it = m_entries.erase(it);
            }
            else
            {
                ++it;
            }
        }
    }

    bool instance_culling::add(draw_item& item, const core::math::aabb& bounds, float max_distance)
    {
        const std::optional<std::array<uint32_t, 4>> layout = instance_cull_layout(item.instance_stride);
        if (!supported() || !item.indirect_buffer.valid() || !item.instance_buffer.valid() ||
            !item.index_buffer.valid() || !layout || item.instance_count == 0)
        {
            return false;
        }
        auto& gpu = *m_device;
        entry& draw = m_entries[item.draw_index];
        if (draw.last_frame == m_frame && draw.group.valid())
        {
            // A draw met twice in a frame is culled once.
            item.instance_buffer = draw.kept;
            item.indirect_buffer = draw.args;
            return true;
        }
        draw.last_frame = m_frame;

        if (draw.capacity < item.instance_count || draw.stride != item.instance_stride)
        {
            release(draw);
            // Headroom, so a draw that grows by a few instances does not
            // reallocate every frame.
            const uint32_t capacity = std::max(item.instance_count + item.instance_count / 4, 64u);
            gpu::buffer_descriptor kept{};
            kept.size = static_cast<std::size_t>(capacity) * item.instance_stride;
            kept.usage = gpu::buffer_usage_storage | gpu::buffer_usage_vertex;
            kept.hint = gpu::buffer_usage_hint::static_data;
            draw.kept = gpu.create_buffer(kept);
            gpu.set_debug_name(draw.kept, "culled instances");
            gpu::buffer_descriptor args{};
            args.size = args_size;
            // Copied from as well, into the readback of the kept counts.
            args.usage = gpu::buffer_usage_storage | gpu::buffer_usage_indirect | gpu::buffer_usage_copy_src;
            args.hint = gpu::buffer_usage_hint::static_data;
            draw.args = gpu.create_buffer(args);
            gpu.set_debug_name(draw.args, "culled instances draw");
            if (!draw.kept.valid() || !draw.args.valid())
            {
                release(draw);
                return false;
            }
            draw.capacity = capacity;
            draw.stride = item.instance_stride;
        }

        gpu_instance_cull_params params{};
        params.planes = m_planes;
        params.bounds_min = core::math::vec4{bounds.min, 1.0f};
        params.bounds_max = core::math::vec4{bounds.max, 1.0f};
        params.camera = core::math::vec4{m_camera, max_distance > 0.0f ? max_distance : 0.0f};
        params.counts = {
            item.instance_count, item.index_count, item.first_index, static_cast<uint32_t>(item.vertex_offset)};
        params.layout = *layout;
        const gpu::upload_allocation uploaded = gpu::upload(gpu, &params, sizeof(params));
        if (!uploaded.valid())
        {
            return false;
        }
        draw.params_offset = uploaded.dynamic_offset();

        if (!draw.group.valid() || draw.group_source != item.instance_buffer ||
            draw.group_upload != gpu.upload_buffer())
        {
            if (draw.group.valid())
            {
                gpu.destroy(draw.group);
            }
            gpu::bind_group_descriptor descriptor{};
            descriptor.layout = m_layout;
            descriptor.entries.push_back(buffer_slot(gpu::shader_bindings::instance_cull_params,
                                                     gpu::binding_kind::uniform_buffer,
                                                     gpu.upload_buffer(),
                                                     sizeof(gpu_instance_cull_params)));
            descriptor.entries.push_back(buffer_slot(
                gpu::shader_bindings::instance_cull_source, gpu::binding_kind::storage_buffer, item.instance_buffer));
            descriptor.entries.push_back(
                buffer_slot(gpu::shader_bindings::instance_cull_kept, gpu::binding_kind::storage_buffer, draw.kept));
            descriptor.entries.push_back(
                buffer_slot(gpu::shader_bindings::instance_cull_args, gpu::binding_kind::storage_buffer, draw.args));
            draw.group = gpu.create_bind_group(descriptor);
            draw.group_source = item.instance_buffer;
            draw.group_upload = gpu.upload_buffer();
            if (!draw.group.valid())
            {
                return false;
            }
        }

        m_frame_records.push_back(item.draw_index);
        const bool animated = item.instance_stride == animated_instance_stride;
        m_frame_animated.push_back(animated ? 1 : 0);
        ++m_frame_draws;
        m_frame_tested += item.instance_count;
        if (animated)
        {
            m_frame_animated_tested += item.instance_count;
        }
        item.instance_buffer = draw.kept;
        item.indirect_buffer = draw.args;
        return true;
    }

    void instance_culling::cull(gpu::command_encoder& encoder)
    {
        if (m_frame_records.empty())
        {
            return;
        }
        // Every draw writes streams of its own, so their dispatches share one
        // compute pass; the render pass that draws them comes after its end.
        auto pass = encoder.begin_compute_pass();
        pass->set_pipeline(m_pipeline);
        for (const uint32_t record : m_frame_records)
        {
            const entry& draw = m_entries.at(record);
            pass->set_bind_group(0, draw.group, {&draw.params_offset, 1});
            pass->dispatch(1, 1, 1);
        }
        pass->end();

        // Each draw's indirect record goes to this frame slot's readback
        // buffer, which @ref begin reads once the slot comes round again.
        auto& gpu = *m_device;
        if (m_readback.size() < gpu.frames_in_flight())
        {
            m_readback.resize(gpu.frames_in_flight());
        }
        readback_slot& slot = m_readback[gpu.frame_slot()];
        const auto draws = static_cast<uint32_t>(m_frame_records.size());
        if (!slot.buffer.valid() || slot.capacity < draws)
        {
            if (slot.buffer.valid())
            {
                gpu.destroy(slot.buffer);
            }
            slot.capacity = std::max(draws + draws / 2, 16u);
            gpu::buffer_descriptor descriptor{};
            descriptor.size = static_cast<std::size_t>(slot.capacity) * args_size;
            descriptor.usage = gpu::buffer_usage_copy_dst;
            descriptor.hint = gpu::buffer_usage_hint::stream_data;
            slot.buffer = gpu.create_buffer(descriptor);
            gpu.set_debug_name(slot.buffer, "instance cull count readback");
        }
        if (slot.buffer.valid())
        {
            for (uint32_t i = 0; i < draws; ++i)
            {
                encoder.copy_buffer_to_buffer(m_entries.at(m_frame_records[i]).args,
                                              0,
                                              slot.buffer,
                                              static_cast<std::size_t>(i) * args_size,
                                              args_size);
            }
            slot.draws = draws;
            slot.tested = m_frame_tested;
            slot.animated = m_frame_animated;
            slot.animated_tested = m_frame_animated_tested;
        }
        m_frame_records.clear();
    }
} // namespace rendering_engine
