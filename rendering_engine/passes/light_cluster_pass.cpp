// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/passes/light_cluster_pass.hpp>

#include <algorithm>

#include <rendering_engine/gpu/bind_group.hpp>
#include <rendering_engine/gpu/buffer.hpp>
#include <rendering_engine/gpu/command_encoder.hpp>
#include <rendering_engine/gpu/device.hpp>
#include <rendering_engine/gpu/pipeline.hpp>
#include <rendering_engine/gpu/shader_bindings.hpp>
#include <rendering_engine/gpu/shader_compiler.hpp>
#include <rendering_engine/lighting/reflection_probes.hpp>

namespace rendering_engine
{
    namespace
    {
        // The kernel's workgroup size (local_size_x in light_clusters.hlsl).
        constexpr uint32_t workgroup_size = 64;

        gpu::buffer make_buffer(
            gpu::device& device, size_t size, gpu::buffer_usage usage, gpu::buffer_usage_hint hint, const char* name)
        {
            gpu::buffer_descriptor descriptor{};
            descriptor.size = size;
            descriptor.usage = usage;
            descriptor.hint = hint;
            const gpu::buffer buffer = device.create_buffer(descriptor);
            device.set_debug_name(buffer, name);
            return buffer;
        }
    } // namespace

    // What the pass keeps for one view: the grid's parameters (rewritten
    // every frame), the lights' bounding spheres (as far as this frame's
    // lights reach), the two lists the dispatch writes, and the group over
    // them; and the last parameters built from a camera, written again on a
    // frame without one.
    struct light_cluster_pass::view_state final : pass_view_state
    {
        explicit view_state(const light_cluster_pass& owner) : device(owner.m_device)
        {
            auto& gpu = *device;
            params = make_buffer(gpu,
                                 sizeof(gpu_light_cluster_params),
                                 gpu::buffer_usage_uniform,
                                 gpu::buffer_usage_hint::dynamic_data,
                                 "light cluster params");
            bounds = make_buffer(gpu,
                                 static_cast<size_t>(owner.m_local_light_budget) * sizeof(core::math::vec4),
                                 gpu::buffer_usage_storage,
                                 gpu::buffer_usage_hint::dynamic_data,
                                 "light cluster bounds");
            clusters = make_buffer(gpu,
                                   static_cast<size_t>(light_cluster_count) * 2 * sizeof(uint32_t),
                                   gpu::buffer_usage_storage,
                                   gpu::buffer_usage_hint::static_data,
                                   "light clusters");
            indices =
                make_buffer(gpu,
                            static_cast<size_t>(light_cluster_count) * owner.m_lights_per_cluster * sizeof(uint32_t),
                            gpu::buffer_usage_storage,
                            gpu::buffer_usage_hint::static_data,
                            "light cluster indices");
            probe_clusters = make_buffer(gpu,
                                         static_cast<size_t>(light_cluster_count) * 2 * sizeof(uint32_t),
                                         gpu::buffer_usage_storage,
                                         gpu::buffer_usage_hint::static_data,
                                         "reflection probe clusters");
            probe_indices = make_buffer(gpu,
                                        static_cast<size_t>(light_cluster_count) * max_reflection_probes_per_cluster *
                                            sizeof(uint32_t),
                                        gpu::buffer_usage_storage,
                                        gpu::buffer_usage_hint::static_data,
                                        "reflection probe cluster indices");
        }

        // Builds the group over the view's buffers and @p probes, the
        // renderer's reflection probe records.
        void build_group(const light_cluster_pass& owner, gpu::buffer probes)
        {
            auto& gpu = *device;
            if (bind_group.valid())
            {
                gpu.destroy(bind_group);
            }
            const auto buffer_slot = [](uint32_t binding, gpu::binding_kind kind, gpu::buffer buffer)
            {
                gpu::binding_value value{};
                value.binding = binding;
                value.kind = kind;
                value.buffer_value = buffer;
                return value;
            };
            gpu::bind_group_descriptor group_descriptor{};
            group_descriptor.layout = owner.m_layout;
            group_descriptor.entries.push_back(
                buffer_slot(gpu::shader_bindings::light_cluster_params, gpu::binding_kind::uniform_buffer, params));
            group_descriptor.entries.push_back(
                buffer_slot(gpu::shader_bindings::light_cluster_bounds, gpu::binding_kind::storage_buffer, bounds));
            group_descriptor.entries.push_back(
                buffer_slot(gpu::shader_bindings::light_clusters, gpu::binding_kind::storage_buffer, clusters));
            group_descriptor.entries.push_back(
                buffer_slot(gpu::shader_bindings::light_cluster_indices, gpu::binding_kind::storage_buffer, indices));
            group_descriptor.entries.push_back(
                buffer_slot(gpu::shader_bindings::reflection_probes, gpu::binding_kind::storage_buffer, probes));
            group_descriptor.entries.push_back(buffer_slot(
                gpu::shader_bindings::reflection_probe_clusters, gpu::binding_kind::storage_buffer, probe_clusters));
            group_descriptor.entries.push_back(buffer_slot(
                gpu::shader_bindings::reflection_probe_indices, gpu::binding_kind::storage_buffer, probe_indices));
            bind_group = gpu.create_bind_group(group_descriptor);
            bound_probes = probes;
        }

        ~view_state() override
        {
            if (bind_group.valid())
            {
                device->destroy(bind_group);
            }
            for (gpu::buffer buffer : {params, bounds, clusters, indices, probe_clusters, probe_indices})
            {
                if (buffer.valid())
                {
                    device->destroy(buffer);
                }
            }
        }

        view_state(const view_state&) = delete;
        view_state& operator=(const view_state&) = delete;

        gpu::device* device;
        gpu::buffer params{};
        gpu::buffer bounds{};
        gpu::buffer clusters{};
        gpu::buffer indices{};
        gpu::buffer probe_clusters{};
        gpu::buffer probe_indices{};
        gpu::bind_group bind_group{};
        // The probe records the group was built over.
        gpu::buffer bound_probes{};
        gpu_light_cluster_params last_params{};
    };

    light_cluster_pass::light_cluster_pass(gpu::device& device, uint32_t local_light_budget)
        : m_device(&device), m_local_light_budget(std::max(local_light_budget, 1u)),
          m_lights_per_cluster(std::min(m_local_light_budget, max_lights_per_cluster))
    {
        auto& gpu = *m_device;

        gpu::shader_module_descriptor shader_descriptor{};
        shader_descriptor.stage = gpu::shader_stage::compute;
        shader_descriptor.code = gpu::compile_library_shader(
            "passes/light_clusters.hlsl", gpu::shader_stage::compute, {}, gpu.shader_code_target());
        m_shader = gpu.create_shader_module(shader_descriptor);

        gpu::bind_group_layout_descriptor layout_descriptor{};
        const auto compute_entry = [](uint32_t binding, gpu::binding_kind kind)
        {
            gpu::bind_group_layout_entry entry{binding, kind};
            entry.stages = gpu::shader_stages_compute;
            return entry;
        };
        layout_descriptor.entries.push_back(
            compute_entry(gpu::shader_bindings::light_cluster_params, gpu::binding_kind::uniform_buffer));
        layout_descriptor.entries.push_back(
            compute_entry(gpu::shader_bindings::light_cluster_bounds, gpu::binding_kind::storage_buffer));
        layout_descriptor.entries.push_back(
            compute_entry(gpu::shader_bindings::light_clusters, gpu::binding_kind::storage_buffer));
        layout_descriptor.entries.push_back(
            compute_entry(gpu::shader_bindings::light_cluster_indices, gpu::binding_kind::storage_buffer));
        layout_descriptor.entries.push_back(
            compute_entry(gpu::shader_bindings::reflection_probes, gpu::binding_kind::storage_buffer));
        layout_descriptor.entries.push_back(
            compute_entry(gpu::shader_bindings::reflection_probe_clusters, gpu::binding_kind::storage_buffer));
        layout_descriptor.entries.push_back(
            compute_entry(gpu::shader_bindings::reflection_probe_indices, gpu::binding_kind::storage_buffer));
        m_layout = gpu.create_bind_group_layout(layout_descriptor);

        // The records bound on a view no renderer publishes probes to: one
        // zeroed record the count never reaches.
        const gpu_reflection_probe no_probe{};
        gpu::buffer_descriptor no_probes_descriptor{};
        no_probes_descriptor.size = sizeof(gpu_reflection_probe);
        no_probes_descriptor.usage = gpu::buffer_usage_storage;
        no_probes_descriptor.initial_data = &no_probe;
        m_no_probes = gpu.create_buffer(no_probes_descriptor);

        gpu::compute_pipeline_descriptor pipeline_descriptor{};
        pipeline_descriptor.compute_shader = m_shader;
        pipeline_descriptor.bind_group_layouts.push_back(m_layout);
        m_pipeline = gpu.create_compute_pipeline(pipeline_descriptor);

        // The buffers and the group over them are per view (view_state).
    }

    light_cluster_pass::~light_cluster_pass()
    {
        auto& gpu = *m_device;
        if (m_no_probes.valid())
        {
            gpu.destroy(m_no_probes);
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

    void light_cluster_pass::prepare(const frame_context& ctx)
    {
        auto& gpu = *m_device;
        view_state& state = ctx.view_state<view_state>(this, *this);
        const reflection_probe_data* probes = ctx.resources->find(frame_resources::reflection_probes);
        const gpu::buffer probe_records = probes != nullptr && probes->probes.valid() ? probes->probes : m_no_probes;
        const uint32_t probe_count = probes != nullptr ? probes->count : 0u;
        if (!state.bind_group.valid() || state.bound_probes != probe_records)
        {
            state.build_group(*this, probe_records);
        }
        m_bind_group = state.bind_group;

        // The bounding spheres in packed order, as far as the budget
        // reaches (the selection holds no more than it).
        static const view_lights no_lights{};
        pack_light_cluster_bounds(ctx.selected_lights != nullptr ? *ctx.selected_lights : no_lights, m_bound_spheres);
        const auto light_count = static_cast<uint32_t>(std::min<size_t>(m_bound_spheres.size(), m_local_light_budget));
        if (light_count != 0)
        {
            gpu.write_buffer(state.bounds, m_bound_spheres.data(), light_count * sizeof(core::math::vec4));
        }

        // The grid follows the camera's view and unjittered projection:
        // the scene pass jitters only the projection it rasterises with,
        // and the lit materials find their cluster through the same
        // unjittered one, from their view-space position.
        if (ctx.active_camera != nullptr)
        {
            state.last_params = make_light_cluster_params(
                ctx.active_camera->view, ctx.active_camera->projection, light_count, m_lights_per_cluster);
        }
        else
        {
            state.last_params.info[0] = light_count;
        }
        state.last_params.info[2] = probe_count;
        gpu.write_buffer(state.params, &state.last_params, sizeof(gpu_light_cluster_params));

        light_cluster_data clusters{};
        clusters.params = state.params;
        clusters.clusters = state.clusters;
        clusters.indices = state.indices;
        clusters.light_count = light_count;
        clusters.probe_clusters = state.probe_clusters;
        clusters.probe_indices = state.probe_indices;
        ctx.resources->publish(frame_resources::light_clusters, clusters);
    }

    void light_cluster_pass::record(gpu::command_encoder& encoder, const frame_context& ctx)
    {
        (void)ctx;
        auto pass = encoder.begin_compute_pass();
        pass->set_pipeline(m_pipeline);
        pass->set_bind_group(0, m_bind_group);
        pass->dispatch((light_cluster_count + workgroup_size - 1) / workgroup_size, 1, 1);
        pass->end();
    }
} // namespace rendering_engine
