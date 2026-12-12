// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/passes/gpu_culling.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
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
#include <rendering_engine/render_feature_plan.hpp>
#include <rendering_engine/renderables/draw_data.hpp>

namespace
{
    namespace gpu = rendering_engine::gpu;

    // The kernels' workgroup width (local_size_x of each).
    constexpr uint32_t workgroup_width = 64;

    // The most workgroups a dispatch may have along one dimension: the
    // minimum every Vulkan device supports.
    constexpr uint32_t max_groups_x = 65535;

    // Bytes of one indirect record (VkDrawIndexedIndirectCommand).
    constexpr uint32_t record_stride = 20;

    // Bytes of one mesh-task launch: VkDrawMeshTasksIndirectCommandEXT's
    // three words and the task count.
    constexpr uint32_t mesh_launch_stride = 16;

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
    cull_eye camera_cull_eye(const core::math::mat4& world,
                             const core::math::mat4& projection,
                             uint32_t viewport_height,
                             float lod_threshold,
                             bool cone_test)
    {
        cull_eye eye{};
        const bool perspective = projection.m[11] != 0.0f;
        eye.position = core::math::vec3{world.m[12], world.m[13], world.m[14]};
        if (cone_test && perspective)
        {
            eye.test = cull_cone_test::point;
        }
        else if (cone_test)
        {
            const core::math::vec3 forward{-world.m[8], -world.m[9], -world.m[10]};
            const float length = core::math::length(forward);
            if (length > 0.0f)
            {
                eye.position = forward / length;
                eye.test = cull_cone_test::direction;
            }
        }
        // A cluster's level of detail is picked by the pixels its error
        // covers at the view's resolution, at any distance under an
        // orthographic projection.
        const float scale = std::abs(projection.m[5]) * static_cast<float>(viewport_height) * 0.5f;
        eye.lod_scale = perspective ? scale : -scale;
        eye.lod_threshold = lod_threshold;
        return eye;
    }

    gpu_culling::gpu_culling(gpu::device& device, const char* name, bool history)
        : m_device(&device), m_name(name), m_history_enabled(history)
    {
        auto& gpu = *m_device;
        if (!plan_render_features(gpu).runs(render_feature::gpu_culling))
        {
            LOG_INF("%s: no compute or indirect draws on this device; drawing without GPU culling", m_name);
            return;
        }

        m_cull_shader = compile(gpu, "passes/gpu_cull.hlsl");
        m_compact_shader = compile(gpu, "passes/gpu_cull_compact.hlsl");
        m_fixed_slots = !gpu.features().indirect_first_instance;
        if (m_fixed_slots)
        {
            LOG_INF("%s: the device honours no first instance; each record is drawn at its slot", m_name);
        }
        m_clusters_shader = compile(gpu, "passes/gpu_cull_clusters.hlsl");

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
                                       gpu::shader_bindings::cull_history,
                                       gpu::shader_bindings::cull_clusters,
                                       gpu::shader_bindings::cull_tasks,
                                       gpu::shader_bindings::cull_mesh_launches})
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
        pipeline.compute_shader = m_clusters_shader;
        m_clusters_pipeline = gpu.create_compute_pipeline(pipeline);

        // One cluster record (CullCluster, seven float4s): WebGPU binds no
        // storage array smaller than one element.
        gpu::buffer_descriptor clusters{};
        clusters.size = 7 * 4 * sizeof(float);
        clusters.usage = gpu::buffer_usage_storage;
        clusters.hint = gpu::buffer_usage_hint::static_data;
        const std::vector<uint8_t> zeros(clusters.size, 0);
        clusters.initial_data = zeros.data();
        m_empty_clusters = gpu.create_buffer(clusters);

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
        std::vector<gpu::buffer> buffers{m_members, m_batches, m_verdicts, m_history, m_empty_clusters};
        for (const readback_slot& slot : m_readback)
        {
            buffers.push_back(slot.buffer);
        }
        buffers.insert(buffers.end(), m_records.begin(), m_records.end());
        buffers.insert(buffers.end(), m_counts.begin(), m_counts.end());
        buffers.insert(buffers.end(), m_tasks.begin(), m_tasks.end());
        buffers.insert(buffers.end(), m_launches.begin(), m_launches.end());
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
        for (gpu::pipeline pipeline : {m_cull_pipeline, m_compact_pipeline, m_clusters_pipeline})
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
        for (gpu::shader_module shader : {m_cull_shader, m_compact_shader, m_clusters_shader})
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

    void gpu_culling::set_render_origin(const core::math::dvec3& origin)
    {
        if (origin != m_previous_origin)
        {
            // A point at p now was at p + (origin - previous origin) then.
            m_previous_view_projection =
                m_previous_view_projection * core::math::translate(core::math::relative_to(origin, m_previous_origin));
            m_previous_origin = origin;
        }
    }

    void gpu_culling::set_cluster_buffer(gpu::buffer clusters)
    {
        m_cluster_buffer = clusters;
    }

    void gpu_culling::upload(const cull_plan& plan,
                             std::span<const core::math::mat4> view_projections,
                             std::span<const cull_eye> eyes)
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
        if (slot.buffer.valid() && slot.slots != 0)
        {
            uint32_t drawn = 0;
            uint64_t triangles = 0;
            for (uint32_t set = 0; set < 2; ++set)
            {
                // The set's record counts, then its triangle counts.
                const uint32_t batches = slot.counts[set];
                m_readback_scratch.assign(std::size_t{batches} * 2, 0);
                if (batches != 0 && gpu.read_buffer(slot.buffer,
                                                    m_readback_scratch.data(),
                                                    m_readback_scratch.size() * sizeof(uint32_t),
                                                    set * slot.capacity * sizeof(uint32_t)))
                {
                    for (uint32_t batch = 0; batch < batches; ++batch)
                    {
                        drawn += m_readback_scratch[batch];
                        triangles += m_readback_scratch[batches + batch];
                    }
                }
            }
            m_last_culled = slot.slots > drawn ? slot.slots - drawn : 0;
            m_last_triangles = triangles;
        }
        slot.slots = 0;
        slot.counts = {};

        // The pyramid a second phase built last frame is what this frame's
        // first phase may test against.
        m_previous_pyramid_valid = m_pyramid_built_this_frame;
        m_pyramid_built_this_frame = false;

        const std::span<const gpu_cull_member> members = plan.members();
        const std::span<const gpu_cull_batch> batches = plan.batches();
        m_member_count = static_cast<uint32_t>(members.size());
        m_slot_count = plan.record_count();
        m_frame_batches.assign(batches.begin(), batches.end());
        // A device that honours no first instance keeps each record at its
        // slot, whose draw the pass names by the index of its member's draw:
        // a member's slots follow one another, one per cluster, or one.
        m_slot_draw_index.clear();
        if (m_fixed_slots)
        {
            m_slot_draw_index.reserve(m_slot_count);
            for (const gpu_cull_member& member : members)
            {
                m_slot_draw_index.insert(
                    m_slot_draw_index.end(), std::max(member.cluster_count, 1u), member.draw_index);
            }
            for (gpu_cull_batch& batch : m_frame_batches)
            {
                batch.fixed_slots = 1;
            }
        }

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
        // A word per member, then a word per record slot.
        ensure(m_verdicts,
               m_verdicts_capacity,
               (members.size() + m_slot_count) * sizeof(uint32_t),
               gpu::buffer_usage_storage,
               "gpu cull verdicts");
        for (uint32_t set = 0; set < 2; ++set)
        {
            ensure(m_records[set],
                   m_records_capacity[set],
                   static_cast<std::size_t>(plan.record_count()) * record_stride,
                   gpu::buffer_usage_storage | gpu::buffer_usage_indirect,
                   set == 0 ? "gpu cull records" : "gpu cull second-phase records");
            // A record count per batch, then a triangle count per batch.
            ensure(m_counts[set],
                   m_counts_capacity[set],
                   batches.size() * 2 * sizeof(uint32_t),
                   gpu::buffer_usage_storage | gpu::buffer_usage_indirect | gpu::buffer_usage_copy_src,
                   set == 0 ? "gpu cull counts" : "gpu cull second-phase counts");
            // A mesh task (two words) per record slot, and a launch (four
            // words, the shape of an indirect mesh-task command and the
            // task count) per batch.
            ensure(m_tasks[set],
                   m_tasks_capacity[set],
                   static_cast<std::size_t>(plan.record_count()) * 2 * sizeof(uint32_t),
                   gpu::buffer_usage_storage,
                   set == 0 ? "gpu cull mesh tasks" : "gpu cull second-phase mesh tasks");
            ensure(m_launches[set],
                   m_launches_capacity[set],
                   batches.size() * mesh_launch_stride,
                   gpu::buffer_usage_storage | gpu::buffer_usage_indirect,
                   set == 0 ? "gpu cull mesh launches" : "gpu cull second-phase mesh launches");
        }
        if (!members.empty())
        {
            gpu.write_buffer(m_members, members.data(), members.size_bytes());
        }
        if (!m_frame_batches.empty())
        {
            gpu.write_buffer(m_batches, m_frame_batches.data(), m_frame_batches.size() * sizeof(gpu_cull_batch));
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
            if (view < eyes.size())
            {
                entry.eye = core::math::vec4{eyes[view].position, static_cast<float>(eyes[view].test)};
                entry.flags[2] = std::bit_cast<uint32_t>(eyes[view].lod_scale);
                entry.flags[3] = std::bit_cast<uint32_t>(eyes[view].lod_threshold);
            }
        }
        m_views.counts[0] = m_member_count;
        m_views.counts[1] = static_cast<uint32_t>(batches.size());
        // The workgroups along x of the dispatches of a workgroup per batch
        // or member, which they number their batches and members by: a
        // dispatch of more spans rows of this many.
        m_views.counts[2] = max_groups_x;
        m_views.counts[3] = m_slot_count;
    }

    void gpu_culling::rebuild_groups(gpu::texture pyramid, gpu::buffer clusters)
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
            descriptor.entries.push_back(
                buffer_slot(gpu::shader_bindings::cull_clusters, gpu::binding_kind::storage_buffer, clusters));
            descriptor.entries.push_back(
                buffer_slot(gpu::shader_bindings::cull_tasks, gpu::binding_kind::storage_buffer, m_tasks[set]));
            descriptor.entries.push_back(buffer_slot(
                gpu::shader_bindings::cull_mesh_launches, gpu::binding_kind::storage_buffer, m_launches[set]));
            m_groups[set] = gpu.create_bind_group(descriptor);
        }
        m_group_pyramid = pyramid;
        m_group_clusters = clusters;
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
        const bool has_pyramid = pyramid != nullptr && pyramid->texture().valid() && pyramid->levels() != 0;
        // A first phase tests its clusters against the pyramid the second
        // phase built the frame before, if that is the one it is handed.
        const bool test_pyramid =
            has_pyramid && (phase == cull_phase::second || (phase == cull_phase::first && m_previous_pyramid_valid &&
                                                            pyramid->texture() == m_previous_pyramid));
        const gpu::texture pyramid_texture = test_pyramid ? pyramid->texture() : m_empty_pyramid;
        const gpu::buffer clusters = m_cluster_buffer.valid() ? m_cluster_buffer : m_empty_clusters;
        if (m_groups_stale || pyramid_texture != m_group_pyramid || clusters != m_group_clusters)
        {
            rebuild_groups(pyramid_texture, clusters);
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
        m_views.previous_view_projection = m_previous_view_projection;
        if (phase == cull_phase::second && test_pyramid)
        {
            // What the next frame's first phase tests through.
            m_previous_pyramid = pyramid->texture();
            m_previous_view_projection = m_views.views[0].view_projection;
            m_pyramid_built_this_frame = true;
        }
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

        // Each kernel reads what the one before wrote; the pass boundaries
        // order them.
        const auto rows = [](uint32_t count)
        {
            const uint32_t x = std::min(count, max_groups_x);
            return std::array<uint32_t, 2>{x, (count + x - 1) / x};
        };
        if (m_member_count != 0)
        {
            const std::array<uint32_t, 2> groups = rows(m_member_count);
            auto clusters_pass = encoder.begin_compute_pass();
            clusters_pass->set_pipeline(m_clusters_pipeline);
            clusters_pass->set_bind_group(0, m_groups[record_set], {&offset, 1});
            clusters_pass->dispatch(groups[0], groups[1], 1);
            clusters_pass->end();
        }

        const auto batch_count = static_cast<uint32_t>(m_frame_batches.size());
        const std::array<uint32_t, 2> batch_groups = rows(batch_count);
        auto compact = encoder.begin_compute_pass();
        compact->set_pipeline(m_compact_pipeline);
        compact->set_bind_group(0, m_groups[record_set], {&offset, 1});
        compact->dispatch(batch_groups[0], batch_groups[1], 1);
        compact->end();

        // The counts go to this frame slot's readback buffer, which
        // @ref upload reads once the slot comes round again. A first phase
        // keeps only what was visible last frame, so it counts no culling
        // of its own: the frame's members are counted once, by its final
        // dispatch.
        readback_slot& slot = m_readback[gpu.frame_slot()];
        if (!slot.buffer.valid() || slot.capacity < std::size_t{batch_count} * 2)
        {
            if (slot.buffer.valid())
            {
                gpu.destroy(slot.buffer);
            }
            slot.capacity = std::max<std::size_t>(std::size_t{batch_count} * 3, 32);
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
                                          std::size_t{batch_count} * 2 * sizeof(uint32_t));
            slot.counts[record_set] = batch_count;
            if (phase != cull_phase::first)
            {
                slot.slots = m_slot_count;
            }
        }
    }

    void gpu_culling::draw(gpu::render_pass_encoder& encoder, uint32_t batch, uint32_t record_set) const
    {
        const gpu_cull_batch& entry = m_frame_batches[batch];
        if (m_fixed_slots)
        {
            // Each slot's record is drawn on its own, its draw named by the
            // pushed index; a slot the culling dropped draws no instance.
            const gpu::push_constant_range range = per_draw_push_constant_range();
            uint32_t pushed = no_draw_index;
            for (uint32_t slot = entry.first_record; slot < entry.first_record + entry.record_count; ++slot)
            {
                const per_draw_push push{m_slot_draw_index[slot]};
                if (push.draw_index != pushed)
                {
                    encoder.push_constants(range.stages, range.offset, range.size, &push);
                    pushed = push.draw_index;
                }
                encoder.draw_indexed_indirect(m_records[record_set], static_cast<std::size_t>(slot) * record_stride);
            }
            return;
        }
        encoder.draw_indexed_indirect_count(m_records[record_set],
                                            static_cast<std::size_t>(entry.first_record) * record_stride,
                                            m_counts[record_set],
                                            static_cast<std::size_t>(batch) * sizeof(uint32_t),
                                            entry.record_count,
                                            record_stride);
    }

    void gpu_culling::draw_meshes(gpu::render_pass_encoder& encoder, uint32_t batch, uint32_t record_set) const
    {
        encoder.draw_mesh_tasks_indirect(
            m_launches[record_set], static_cast<std::size_t>(batch) * mesh_launch_stride, 1, mesh_launch_stride);
    }

    gpu_culling::mesh_inputs gpu_culling::mesh_buffers(uint32_t record_set) const
    {
        mesh_inputs inputs;
        inputs.members = m_members;
        inputs.batches = m_batches;
        inputs.tasks = m_tasks[record_set];
        inputs.launches = m_launches[record_set];
        inputs.clusters = m_cluster_buffer.valid() ? m_cluster_buffer : m_empty_clusters;
        return inputs;
    }
} // namespace rendering_engine
