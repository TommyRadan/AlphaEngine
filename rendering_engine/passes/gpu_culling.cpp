// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/passes/gpu_culling.hpp>

#include <algorithm>
#include <vector>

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
#include <rendering_engine/gpu/texture.hpp>
#include <rendering_engine/passes/depth_pyramid.hpp>

namespace
{
    namespace gpu = rendering_engine::gpu;

    // The kernels' workgroup width (local_size_x of both).
    constexpr uint32_t workgroup_width = 64;

    // The most workgroups a dispatch may have along one dimension: the
    // minimum every Vulkan device supports.
    constexpr uint32_t max_groups_x = 65535;

    // Bytes of one indirect record (VkDrawIndexedIndirectCommand).
    constexpr uint32_t record_stride = 20;

    gpu::shader_module compile(gpu::device& device, const char* path)
    {
        gpu::shader_module_descriptor descriptor{};
        descriptor.stage = gpu::shader_stage::compute;
        descriptor.code =
            gpu::compile_library_shader(path, gpu::shader_stage::compute, {}, device.shader_code_target());
        return device.create_shader_module(descriptor);
    }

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
    gpu_culling::gpu_culling(gpu::device& device, const char* name, bool history)
        : m_device(&device), m_name(name), m_history_enabled(history)
    {
        auto& gpu = *m_device;
        if (!gpu.features().compute || !gpu.features().indirect_draw)
        {
            LOG_INF("%s: no compute or indirect draws on this device; drawing without GPU culling", m_name);
            return;
        }

        m_cull_shader = compile(gpu, "passes/gpu_cull.hlsl");
        m_compact_shader = compile(gpu, "passes/gpu_cull_compact.hlsl");

        const auto entry = [](uint32_t binding, gpu::binding_kind kind)
        {
            gpu::bind_group_layout_entry value{binding, kind};
            value.stages = gpu::shader_stages_compute;
            return value;
        };
        gpu::bind_group_layout_descriptor layout{};
        auto views = entry(gpu::shader_bindings::cull_views, gpu::binding_kind::uniform_buffer);
        views.has_dynamic_offset = true;
        layout.entries.push_back(views);
        for (const uint32_t binding : {gpu::shader_bindings::cull_members,
                                       gpu::shader_bindings::cull_batches,
                                       gpu::shader_bindings::cull_verdicts,
                                       gpu::shader_bindings::cull_records,
                                       gpu::shader_bindings::cull_counts,
                                       gpu::shader_bindings::cull_history})
        {
            layout.entries.push_back(entry(binding, gpu::binding_kind::storage_buffer));
        }
        layout.entries.push_back(entry(gpu::shader_bindings::cull_depth_pyramid, gpu::binding_kind::texture));
        m_layout = gpu.create_bind_group_layout(layout);

        gpu::compute_pipeline_descriptor pipeline{};
        pipeline.bind_group_layouts.push_back(m_layout);
        pipeline.compute_shader = m_cull_shader;
        m_cull_pipeline = gpu.create_compute_pipeline(pipeline);
        pipeline.compute_shader = m_compact_shader;
        m_compact_pipeline = gpu.create_compute_pipeline(pipeline);

        gpu::texture_descriptor empty{};
        empty.format = gpu::texture_format::r32_float;
        empty.width = 1;
        empty.height = 1;
        empty.usage = gpu::texture_usage_sampled | gpu::texture_usage_storage;
        m_empty_pyramid = gpu.create_texture(empty);

        // Every buffer exists from the start, so the groups can be built
        // before the first plan.
        set_history_slots(1);
    }

    gpu_culling::~gpu_culling()
    {
        auto& gpu = *m_device;
        for (gpu::bind_group group : m_groups)
        {
            if (group.valid())
            {
                gpu.destroy(group);
            }
        }
        std::vector<gpu::buffer> buffers{m_members, m_batches, m_verdicts, m_history};
        for (const readback_slot& slot : m_readback)
        {
            buffers.push_back(slot.buffer);
        }
        buffers.insert(buffers.end(), m_records.begin(), m_records.end());
        buffers.insert(buffers.end(), m_counts.begin(), m_counts.end());
        for (gpu::buffer buffer : buffers)
        {
            if (buffer.valid())
            {
                gpu.destroy(buffer);
            }
        }
        if (m_empty_pyramid.valid())
        {
            gpu.destroy(m_empty_pyramid);
        }
        for (gpu::pipeline pipeline : {m_cull_pipeline, m_compact_pipeline})
        {
            if (pipeline.valid())
            {
                gpu.destroy(pipeline);
            }
        }
        if (m_layout.valid())
        {
            gpu.destroy(m_layout);
        }
        for (gpu::shader_module shader : {m_cull_shader, m_compact_shader})
        {
            if (shader.valid())
            {
                gpu.destroy(shader);
            }
        }
    }

    bool gpu_culling::ensure(
        gpu::buffer& buffer, std::size_t& capacity, std::size_t bytes, uint32_t usage, const char* label)
    {
        bytes = std::max<std::size_t>(bytes, 64);
        if (buffer.valid() && capacity >= bytes)
        {
            return false;
        }
        auto& gpu = *m_device;
        if (buffer.valid())
        {
            gpu.destroy(buffer);
        }
        // Headroom, so a scene that grows by a few draws does not
        // reallocate every frame.
        const std::size_t grown = std::max(bytes + bytes / 2, capacity);
        gpu::buffer_descriptor descriptor{};
        descriptor.size = grown;
        descriptor.usage = usage;
        // What the CPU writes each frame keeps a copy per frame slot; what
        // only the GPU writes lives in device memory.
        descriptor.hint = (usage & gpu::buffer_usage_copy_dst) != 0 ? gpu::buffer_usage_hint::dynamic_data
                                                                    : gpu::buffer_usage_hint::static_data;
        buffer = gpu.create_buffer(descriptor);
        capacity = buffer.valid() ? grown : 0;
        gpu.set_debug_name(buffer, label);
        m_groups_stale = true;
        return true;
    }

    void gpu_culling::set_history_slots(std::size_t slots)
    {
        if (!supported())
        {
            return;
        }
        const std::size_t bytes = std::max<std::size_t>(slots, 1) * sizeof(uint32_t);
        if (m_history.valid() && m_history_capacity >= bytes)
        {
            return;
        }
        // The history is the GPU's alone, but it starts at zero, so its
        // buffer is written once through a staging copy.
        auto& gpu = *m_device;
        if (m_history.valid())
        {
            gpu.destroy(m_history);
        }
        const std::size_t grown = std::max<std::size_t>(bytes + bytes / 2, 64);
        gpu::buffer_descriptor descriptor{};
        descriptor.size = grown;
        descriptor.usage = gpu::buffer_usage_storage | gpu::buffer_usage_copy_dst;
        descriptor.hint = gpu::buffer_usage_hint::static_data;
        const std::vector<uint8_t> zeros(grown, 0);
        descriptor.initial_data = zeros.data();
        m_history = gpu.create_buffer(descriptor);
        m_history_capacity = m_history.valid() ? grown : 0;
        gpu.set_debug_name(m_history, "gpu cull history");
        m_groups_stale = true;
    }

    void gpu_culling::upload(const cull_plan& plan, std::span<const core::math::mat4> view_projections)
    {
        if (!supported())
        {
            return;
        }
        auto& gpu = *m_device;

        // The frame that last used this slot has finished (the device
        // waited for it when it began this frame): what it kept is back.
        if (m_readback.size() < gpu.frames_in_flight())
        {
            m_readback.resize(gpu.frames_in_flight());
        }
        readback_slot& slot = m_readback[gpu.frame_slot()];
        if (slot.buffer.valid() && slot.members != 0)
        {
            uint32_t drawn = 0;
            for (uint32_t set = 0; set < 2; ++set)
            {
                m_readback_scratch.assign(slot.counts[set], 0);
                if (slot.counts[set] != 0 && gpu.read_buffer(slot.buffer,
                                                             m_readback_scratch.data(),
                                                             m_readback_scratch.size() * sizeof(uint32_t),
                                                             set * slot.capacity * sizeof(uint32_t)))
                {
                    for (const uint32_t count : m_readback_scratch)
                    {
                        drawn += count;
                    }
                }
            }
            m_last_culled = slot.members > drawn ? slot.members - drawn : 0;
        }
        slot.members = 0;
        slot.counts = {};

        const std::span<const gpu_cull_member> members = plan.members();
        const std::span<const gpu_cull_batch> batches = plan.batches();
        m_member_count = static_cast<uint32_t>(members.size());
        m_frame_batches.assign(batches.begin(), batches.end());

        ensure(m_members,
               m_members_capacity,
               members.size_bytes(),
               gpu::buffer_usage_storage | gpu::buffer_usage_copy_dst,
               "gpu cull members");
        ensure(m_batches,
               m_batches_capacity,
               batches.size_bytes(),
               gpu::buffer_usage_storage | gpu::buffer_usage_copy_dst,
               "gpu cull batches");
        ensure(m_verdicts,
               m_verdicts_capacity,
               members.size() * sizeof(uint32_t),
               gpu::buffer_usage_storage,
               "gpu cull verdicts");
        for (uint32_t set = 0; set < 2; ++set)
        {
            ensure(m_records[set],
                   m_records_capacity[set],
                   static_cast<std::size_t>(plan.record_count()) * record_stride,
                   gpu::buffer_usage_storage | gpu::buffer_usage_indirect,
                   set == 0 ? "gpu cull records" : "gpu cull second-phase records");
            ensure(m_counts[set],
                   m_counts_capacity[set],
                   batches.size() * sizeof(uint32_t),
                   gpu::buffer_usage_storage | gpu::buffer_usage_indirect | gpu::buffer_usage_copy_src,
                   set == 0 ? "gpu cull counts" : "gpu cull second-phase counts");
        }
        if (!members.empty())
        {
            gpu.write_buffer(m_members, members.data(), members.size_bytes());
        }
        if (!batches.empty())
        {
            gpu.write_buffer(m_batches, batches.data(), batches.size_bytes());
        }

        m_views = gpu_cull_views{};
        const std::size_t view_count = std::min<std::size_t>(view_projections.size(), max_cull_views);
        for (std::size_t view = 0; view < view_count; ++view)
        {
            gpu_cull_view& entry = m_views.views[view];
            entry.view_projection = view_projections[view];
            const core::math::frustum planes = core::math::frustum::from_view_projection(view_projections[view]);
            for (std::size_t plane = 0; plane < entry.planes.size(); ++plane)
            {
                entry.planes[plane] = planes.planes[plane];
            }
        }
        m_views.counts[0] = m_member_count;
        m_views.counts[1] = static_cast<uint32_t>(batches.size());
        // The compaction's workgroups along x, which it numbers its batches by.
        m_views.counts[2] = std::min(static_cast<uint32_t>(batches.size()), max_groups_x);
    }

    void gpu_culling::rebuild_groups(gpu::texture pyramid)
    {
        auto& gpu = *m_device;
        for (uint32_t set = 0; set < 2; ++set)
        {
            if (m_groups[set].valid())
            {
                gpu.destroy(m_groups[set]);
            }
            gpu::bind_group_descriptor descriptor{};
            descriptor.layout = m_layout;
            descriptor.entries.push_back(buffer_slot(gpu::shader_bindings::cull_views,
                                                     gpu::binding_kind::uniform_buffer,
                                                     gpu.upload_buffer(),
                                                     sizeof(gpu_cull_views)));
            descriptor.entries.push_back(
                buffer_slot(gpu::shader_bindings::cull_members, gpu::binding_kind::storage_buffer, m_members));
            descriptor.entries.push_back(
                buffer_slot(gpu::shader_bindings::cull_batches, gpu::binding_kind::storage_buffer, m_batches));
            descriptor.entries.push_back(
                buffer_slot(gpu::shader_bindings::cull_verdicts, gpu::binding_kind::storage_buffer, m_verdicts));
            descriptor.entries.push_back(
                buffer_slot(gpu::shader_bindings::cull_records, gpu::binding_kind::storage_buffer, m_records[set]));
            descriptor.entries.push_back(
                buffer_slot(gpu::shader_bindings::cull_counts, gpu::binding_kind::storage_buffer, m_counts[set]));
            descriptor.entries.push_back(
                buffer_slot(gpu::shader_bindings::cull_history, gpu::binding_kind::storage_buffer, m_history));
            gpu::binding_value texture{};
            texture.binding = gpu::shader_bindings::cull_depth_pyramid;
            texture.kind = gpu::binding_kind::texture;
            texture.texture_value = pyramid;
            descriptor.entries.push_back(texture);
            m_groups[set] = gpu.create_bind_group(descriptor);
        }
        m_group_pyramid = pyramid;
        m_groups_stale = false;
    }

    void gpu_culling::cull(gpu::command_encoder& encoder,
                           cull_phase phase,
                           uint32_t record_set,
                           const depth_pyramid* pyramid)
    {
        if (!supported() || m_frame_batches.empty())
        {
            return;
        }
        auto& gpu = *m_device;
        const bool test_pyramid =
            phase == cull_phase::second && pyramid != nullptr && pyramid->texture().valid() && pyramid->levels() != 0;
        const gpu::texture pyramid_texture = test_pyramid ? pyramid->texture() : m_empty_pyramid;
        if (m_groups_stale || pyramid_texture != m_group_pyramid)
        {
            rebuild_groups(pyramid_texture);
        }

        for (gpu_cull_view& view : m_views.views)
        {
            view.flags[0] = static_cast<uint32_t>(phase);
            view.flags[1] = test_pyramid ? 1u : 0u;
        }
        m_views.pyramid = {test_pyramid ? pyramid->levels() : 0u,
                           0u,
                           test_pyramid ? pyramid->width() : 0u,
                           test_pyramid ? pyramid->height() : 0u};
        const gpu::upload_allocation views = gpu::upload(gpu, &m_views, sizeof(gpu_cull_views));
        if (!views.valid())
        {
            return;
        }
        const uint32_t offset = views.dynamic_offset();

        auto pass = encoder.begin_compute_pass();
        pass->set_pipeline(m_cull_pipeline);
        pass->set_bind_group(0, m_groups[record_set], {&offset, 1});
        pass->dispatch((m_member_count + workgroup_width - 1) / workgroup_width, 1, 1);
        pass->end();

        // The compaction reads every verdict the test wrote; the pass
        // boundary orders the two.
        const auto batch_count = static_cast<uint32_t>(m_frame_batches.size());
        const uint32_t groups_x = std::min(batch_count, max_groups_x);
        const uint32_t groups_y = (batch_count + groups_x - 1) / groups_x;
        auto compact = encoder.begin_compute_pass();
        compact->set_pipeline(m_compact_pipeline);
        compact->set_bind_group(0, m_groups[record_set], {&offset, 1});
        compact->dispatch(groups_x, groups_y, 1);
        compact->end();

        // The counts go to this frame slot's readback buffer, which
        // @ref upload reads once the slot comes round again. A first phase
        // keeps only what was visible last frame, so it counts no culling
        // of its own: the frame's members are counted once, by its final
        // dispatch.
        readback_slot& slot = m_readback[gpu.frame_slot()];
        if (!slot.buffer.valid() || slot.capacity < batch_count)
        {
            if (slot.buffer.valid())
            {
                gpu.destroy(slot.buffer);
            }
            slot.capacity = std::max<std::size_t>(batch_count + batch_count / 2, 16);
            gpu::buffer_descriptor descriptor{};
            descriptor.size = 2 * slot.capacity * sizeof(uint32_t);
            descriptor.usage = gpu::buffer_usage_copy_dst;
            descriptor.hint = gpu::buffer_usage_hint::stream_data;
            slot.buffer = gpu.create_buffer(descriptor);
            gpu.set_debug_name(slot.buffer, "gpu cull count readback");
            slot.counts = {};
        }
        if (slot.buffer.valid())
        {
            encoder.copy_buffer_to_buffer(m_counts[record_set],
                                          0,
                                          slot.buffer,
                                          record_set * slot.capacity * sizeof(uint32_t),
                                          batch_count * sizeof(uint32_t));
            slot.counts[record_set] = batch_count;
            if (phase != cull_phase::first)
            {
                slot.members = m_member_count;
            }
        }
    }

    void gpu_culling::draw(gpu::render_pass_encoder& encoder, uint32_t batch, uint32_t record_set) const
    {
        const gpu_cull_batch& entry = m_frame_batches[batch];
        encoder.draw_indexed_indirect_count(m_records[record_set],
                                            static_cast<std::size_t>(entry.first_record) * record_stride,
                                            m_counts[record_set],
                                            static_cast<std::size_t>(batch) * sizeof(uint32_t),
                                            entry.member_count,
                                            record_stride);
    }
} // namespace rendering_engine
