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

namespace rendering_engine
{
    namespace
    {
        // The kernel's workgroup size (local_size_x in light_clusters.comp.glsl).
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

    light_cluster_pass::light_cluster_pass(gpu::device& device, uint32_t local_light_budget)
        : m_device(&device), m_local_light_budget(std::max(local_light_budget, 1u)),
          m_lights_per_cluster(std::min(m_local_light_budget, max_lights_per_cluster))
    {
        auto& gpu = *m_device;

        m_params = make_buffer(gpu,
                               sizeof(gpu_light_cluster_params),
                               gpu::buffer_usage_uniform,
                               gpu::buffer_usage_hint::dynamic_data,
                               "light cluster params");
        m_bounds = make_buffer(gpu,
                               static_cast<size_t>(m_local_light_budget) * sizeof(core::math::vec4),
                               gpu::buffer_usage_storage,
                               gpu::buffer_usage_hint::dynamic_data,
                               "light cluster bounds");
        m_clusters = make_buffer(gpu,
                                 static_cast<size_t>(light_cluster_count) * 2 * sizeof(uint32_t),
                                 gpu::buffer_usage_storage,
                                 gpu::buffer_usage_hint::static_data,
                                 "light clusters");
        m_indices = make_buffer(gpu,
                                static_cast<size_t>(light_cluster_count) * m_lights_per_cluster * sizeof(uint32_t),
                                gpu::buffer_usage_storage,
                                gpu::buffer_usage_hint::static_data,
                                "light cluster indices");

        gpu::shader_module_descriptor shader_descriptor{};
        shader_descriptor.stage = gpu::shader_stage::compute;
        shader_descriptor.spirv =
            gpu::compile_library_shader("passes/light_clusters.comp.glsl", gpu::shader_stage::compute);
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
        m_layout = gpu.create_bind_group_layout(layout_descriptor);

        gpu::compute_pipeline_descriptor pipeline_descriptor{};
        pipeline_descriptor.compute_shader = m_shader;
        pipeline_descriptor.bind_group_layouts.push_back(m_layout);
        m_pipeline = gpu.create_compute_pipeline(pipeline_descriptor);

        const auto buffer_slot = [](uint32_t binding, gpu::binding_kind kind, gpu::buffer buffer)
        {
            gpu::binding_value value{};
            value.binding = binding;
            value.kind = kind;
            value.buffer_value = buffer;
            return value;
        };
        gpu::bind_group_descriptor group_descriptor{};
        group_descriptor.layout = m_layout;
        group_descriptor.entries.push_back(
            buffer_slot(gpu::shader_bindings::light_cluster_params, gpu::binding_kind::uniform_buffer, m_params));
        group_descriptor.entries.push_back(
            buffer_slot(gpu::shader_bindings::light_cluster_bounds, gpu::binding_kind::storage_buffer, m_bounds));
        group_descriptor.entries.push_back(
            buffer_slot(gpu::shader_bindings::light_clusters, gpu::binding_kind::storage_buffer, m_clusters));
        group_descriptor.entries.push_back(
            buffer_slot(gpu::shader_bindings::light_cluster_indices, gpu::binding_kind::storage_buffer, m_indices));
        m_bind_group = gpu.create_bind_group(group_descriptor);
    }

    light_cluster_pass::~light_cluster_pass()
    {
        auto& gpu = *m_device;
        if (m_bind_group.valid())
        {
            gpu.destroy(m_bind_group);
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
        for (gpu::buffer buffer : {m_params, m_bounds, m_clusters, m_indices})
        {
            if (buffer.valid())
            {
                gpu.destroy(buffer);
            }
        }
    }

    void light_cluster_pass::prepare(const frame_context& ctx)
    {
        auto& gpu = *m_device;

        // The bounding spheres in packed order, as far as the budget
        // reaches (the selection holds no more than it).
        static const view_lights no_lights{};
        pack_light_cluster_bounds(ctx.selected_lights != nullptr ? *ctx.selected_lights : no_lights, m_bound_spheres);
        const auto light_count = static_cast<uint32_t>(std::min<size_t>(m_bound_spheres.size(), m_local_light_budget));
        if (light_count != 0)
        {
            gpu.write_buffer(m_bounds, m_bound_spheres.data(), light_count * sizeof(core::math::vec4));
        }

        // The grid follows the camera's view and unjittered projection:
        // the scene pass jitters only the projection it rasterises with,
        // and the lit materials find their cluster through the same
        // unjittered one, from their view-space position.
        if (ctx.active_camera != nullptr)
        {
            m_last_params = make_light_cluster_params(
                ctx.active_camera->view, ctx.active_camera->projection, light_count, m_lights_per_cluster);
        }
        else
        {
            m_last_params.info[0] = light_count;
        }
        gpu.write_buffer(m_params, &m_last_params, sizeof(gpu_light_cluster_params));

        light_cluster_data clusters{};
        clusters.params = m_params;
        clusters.clusters = m_clusters;
        clusters.indices = m_indices;
        clusters.light_count = light_count;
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
