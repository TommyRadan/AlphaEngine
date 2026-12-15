// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/wireframe_edges.hpp>

#include <algorithm>

#include <core/log.hpp>
#include <rendering_engine/gpu/bind_group.hpp>
#include <rendering_engine/gpu/buffer.hpp>
#include <rendering_engine/gpu/command_encoder.hpp>
#include <rendering_engine/gpu/device.hpp>
#include <rendering_engine/gpu/pipeline.hpp>
#include <rendering_engine/gpu/shader.hpp>
#include <rendering_engine/gpu/shader_bindings.hpp>
#include <rendering_engine/gpu/shader_compiler.hpp>

namespace
{
    namespace gpu = rendering_engine::gpu;

    // Invocations per workgroup of the kernel (numthreads in wireframe_edges.hlsl).
    constexpr uint32_t workgroup_size = 64;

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
    bool draws_wireframe_as_lines(const gpu::device_features& features) noexcept
    {
        return !features.fill_mode_non_solid;
    }

    void triangle_edges(std::span<const uint32_t> triangles, std::vector<uint32_t>& edges)
    {
        edges.clear();
        const std::size_t triangle_count = triangles.size() / 3;
        edges.reserve(triangle_count * 6);
        for (std::size_t triangle = 0; triangle < triangle_count; ++triangle)
        {
            const uint32_t a = triangles[triangle * 3];
            const uint32_t b = triangles[triangle * 3 + 1];
            const uint32_t c = triangles[triangle * 3 + 2];
            edges.insert(edges.end(), {a, b, b, c, c, a});
        }
    }

    bool wireframe_edges::ensure_pipeline(gpu::device& device)
    {
        if (m_pipeline_tried)
        {
            return m_pipeline.valid();
        }
        m_pipeline_tried = true;
        if (!device.features().compute)
        {
            LOG_WRN("wireframe: the device has no compute and draws no polygon as lines; wireframes draw filled");
            return false;
        }
        gpu::shader_module_descriptor shader{};
        shader.stage = gpu::shader_stage::compute;
        shader.code = gpu::compile_library_shader(
            "passes/wireframe_edges.hlsl", gpu::shader_stage::compute, {}, device.shader_code_target());
        m_shader = device.create_shader_module(shader);

        const auto entry = [](uint32_t binding, gpu::binding_kind kind)
        {
            gpu::bind_group_layout_entry value{binding, kind};
            value.stages = gpu::shader_stages_compute;
            return value;
        };
        gpu::bind_group_layout_descriptor layout{};
        auto params = entry(gpu::shader_bindings::wireframe_edge_params, gpu::binding_kind::uniform_buffer);
        params.has_dynamic_offset = true;
        layout.entries.push_back(params);
        layout.entries.push_back(
            entry(gpu::shader_bindings::wireframe_edge_triangles, gpu::binding_kind::storage_buffer));
        layout.entries.push_back(entry(gpu::shader_bindings::wireframe_edge_lines, gpu::binding_kind::storage_buffer));
        m_layout = device.create_bind_group_layout(layout);

        gpu::compute_pipeline_descriptor pipeline{};
        pipeline.bind_group_layouts.push_back(m_layout);
        pipeline.compute_shader = m_shader;
        m_pipeline = device.create_compute_pipeline(pipeline);
        if (!m_pipeline.valid())
        {
            LOG_ERR("wireframe: the edge kernel could not be built; wireframes draw filled");
        }
        return m_pipeline.valid();
    }

    wireframe_edges::edges
    wireframe_edges::prepare(gpu::device& device, gpu::buffer indices, uint32_t first_index, uint32_t index_count)
    {
        const uint32_t triangle_count = index_count / 3;
        if (!indices.valid() || triangle_count == 0 || !ensure_pipeline(device))
        {
            return {};
        }
        const auto found = std::find_if(m_runs.begin(),
                                        m_runs.end(),
                                        [&](const run& kept) {
                                            return kept.indices == indices && kept.first_index == first_index &&
                                                   kept.index_count == index_count;
                                        });
        if (found != m_runs.end())
        {
            found->last_used = m_frame;
            return {found->edges, triangle_count * 6};
        }
        gpu::buffer_descriptor descriptor{};
        descriptor.size = std::size_t{triangle_count} * 6 * sizeof(uint32_t);
        descriptor.usage = gpu::buffer_usage_index | gpu::buffer_usage_storage;
        descriptor.hint = gpu::buffer_usage_hint::static_data;
        const gpu::buffer edges = device.create_buffer(descriptor);
        if (!edges.valid())
        {
            return {};
        }
        device.set_debug_name(edges, "wireframe edges");
        m_runs.push_back(run{indices, first_index, index_count, edges, m_frame, false});
        return {edges, triangle_count * 6};
    }

    void wireframe_edges::record(gpu::device& device, gpu::command_encoder& encoder)
    {
        const bool pending = std::any_of(m_runs.begin(), m_runs.end(), [](const run& kept) { return !kept.written; });
        if (!pending || !m_pipeline.valid())
        {
            return;
        }
        // Every run writes a buffer of its own, so the dispatches share one
        // pass; each group lives for its one dispatch.
        std::vector<gpu::bind_group> groups;
        encoder.push_debug_group("wireframe edges");
        auto pass = encoder.begin_compute_pass();
        pass->set_pipeline(m_pipeline);
        for (run& kept : m_runs)
        {
            if (kept.written)
            {
                continue;
            }
            gpu_wireframe_edge_params params{};
            params.first_index = kept.first_index;
            params.triangle_count = kept.index_count / 3;
            const gpu::upload_allocation uploaded = gpu::upload(device, &params, sizeof(params));
            if (!uploaded.valid())
            {
                break;
            }
            gpu::bind_group_descriptor descriptor{};
            descriptor.layout = m_layout;
            descriptor.entries.push_back(buffer_slot(gpu::shader_bindings::wireframe_edge_params,
                                                     gpu::binding_kind::uniform_buffer,
                                                     device.upload_buffer(),
                                                     sizeof(gpu_wireframe_edge_params)));
            descriptor.entries.push_back(buffer_slot(
                gpu::shader_bindings::wireframe_edge_triangles, gpu::binding_kind::storage_buffer, kept.indices));
            descriptor.entries.push_back(
                buffer_slot(gpu::shader_bindings::wireframe_edge_lines, gpu::binding_kind::storage_buffer, kept.edges));
            const gpu::bind_group group = device.create_bind_group(descriptor);
            if (!group.valid())
            {
                break;
            }
            groups.push_back(group);
            const uint32_t offset = uploaded.dynamic_offset();
            pass->set_bind_group(0, group, {&offset, 1});
            pass->dispatch((params.triangle_count + workgroup_size - 1) / workgroup_size, 1, 1);
            kept.written = true;
        }
        pass->end();
        encoder.pop_debug_group();
        for (const gpu::bind_group group : groups)
        {
            device.destroy(group);
        }
    }

    void wireframe_edges::end_frame(gpu::device& device)
    {
        std::erase_if(m_runs,
                      [&](const run& kept)
                      {
                          if (m_frame - kept.last_used < idle_frames)
                          {
                              return false;
                          }
                          device.destroy(kept.edges);
                          return true;
                      });
        ++m_frame;
    }

    void wireframe_edges::quit(gpu::device& device)
    {
        for (const run& kept : m_runs)
        {
            device.destroy(kept.edges);
        }
        m_runs.clear();
        if (m_pipeline.valid())
        {
            device.destroy(m_pipeline);
        }
        if (m_layout.valid())
        {
            device.destroy(m_layout);
        }
        if (m_shader.valid())
        {
            device.destroy(m_shader);
        }
        m_pipeline = {};
        m_layout = {};
        m_shader = {};
        m_pipeline_tried = false;
    }
} // namespace rendering_engine
