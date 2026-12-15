// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/wireframe_edges.hpp>

#include <algorithm>
#include <functional>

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

    gpu::binding_value buffer_slot(
        uint32_t binding, gpu::binding_kind kind, gpu::buffer buffer, std::size_t size = 0, std::size_t offset = 0)
    {
        gpu::binding_value value{};
        value.binding = binding;
        value.kind = kind;
        value.buffer_value = buffer;
        value.offset = offset;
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

    wireframe_edge_plan
    plan_wireframe_edges(uint32_t first_index, uint32_t index_count, const gpu::device_limits& limits) noexcept
    {
        wireframe_edge_plan plan{};
        const uint32_t triangles = index_count / 3;
        if (triangles == 0)
        {
            return plan;
        }
        // The run's own indices, from the aligned offset at or before them.
        const std::size_t alignment = std::max<std::size_t>(limits.storage_buffer_offset_alignment, sizeof(uint32_t));
        const std::size_t first_byte = std::size_t{first_index} * sizeof(uint32_t);
        plan.index_offset = first_byte / alignment * alignment;
        plan.index_size = first_byte + std::size_t{triangles} * 3 * sizeof(uint32_t) - plan.index_offset;
        plan.params.first_index = static_cast<uint32_t>((first_byte - plan.index_offset) / sizeof(uint32_t));
        plan.params.triangle_count = triangles;
        plan.workgroups = (triangles + wireframe_edge_workgroup_size - 1) / wireframe_edge_workgroup_size;
        plan.edge_size = std::size_t{triangles} * 6 * sizeof(uint32_t);
        const auto within = [](uint64_t value, uint64_t limit) { return limit == 0 || value <= limit; };
        plan.fits = within(plan.workgroups, limits.max_compute_workgroup_count[0]) &&
                    within(plan.index_size, limits.max_storage_buffer_range) &&
                    within(plan.edge_size, limits.max_storage_buffer_range) &&
                    within(plan.edge_size, limits.max_buffer_size);
        return plan;
    }

    std::size_t wireframe_edges::run_key_hash::operator()(const run_key& key) const noexcept
    {
        const std::size_t geometry = std::hash<const mesh_asset*>{}(key.geometry);
        const std::size_t range = std::hash<uint64_t>{}((uint64_t{key.first_index} << 32) | key.index_count);
        return geometry ^ (range + 0x9e3779b97f4a7c15ull + (geometry << 6) + (geometry >> 2));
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

    wireframe_edges::edges wireframe_edges::prepare(gpu::device& device,
                                                    const std::shared_ptr<const mesh_asset>& geometry,
                                                    gpu::buffer indices,
                                                    uint32_t first_index,
                                                    uint32_t index_count)
    {
        if (geometry == nullptr || !indices.valid() || index_count < 3 || !ensure_pipeline(device))
        {
            return {};
        }
        const run_key key{geometry.get(), first_index, index_count};
        if (const auto found = m_runs.find(key); found != m_runs.end())
        {
            run& kept = found->second;
            // A run whose mesh went and whose place another took is stale.
            if (kept.owner.lock() == geometry && kept.indices == indices)
            {
                kept.last_used = m_frame;
                if (!kept.written)
                {
                    return {};
                }
                return {kept.edges, kept.plan.params.triangle_count * 6};
            }
            device.destroy(kept.edges);
            m_runs.erase(found);
        }
        const wireframe_edge_plan plan = plan_wireframe_edges(first_index, index_count, device.limits());
        if (!plan.fits)
        {
            if (std::find(m_oversized.begin(), m_oversized.end(), key) == m_oversized.end())
            {
                m_oversized.push_back(key);
                LOG_WRN("wireframe: a run of %u triangles is beyond the device's limits (%u workgroups, %llu bytes of "
                        "indices, %llu of edges); it draws filled",
                        plan.params.triangle_count,
                        plan.workgroups,
                        static_cast<unsigned long long>(plan.index_size),
                        static_cast<unsigned long long>(plan.edge_size));
            }
            return {};
        }
        gpu::buffer_descriptor descriptor{};
        descriptor.size = plan.edge_size;
        descriptor.usage = gpu::buffer_usage_index | gpu::buffer_usage_storage;
        descriptor.hint = gpu::buffer_usage_hint::static_data;
        const gpu::buffer edges = device.create_buffer(descriptor);
        if (!edges.valid())
        {
            return {};
        }
        device.set_debug_name(edges, "wireframe edges");
        m_runs.emplace(key, run{geometry, indices, plan, edges, m_frame, false});
        return {};
    }

    void wireframe_edges::record(gpu::device& device, gpu::command_encoder& encoder)
    {
        const bool pending =
            std::any_of(m_runs.begin(), m_runs.end(), [](const auto& entry) { return !entry.second.written; });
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
        for (auto& [key, kept] : m_runs)
        {
            if (kept.written)
            {
                continue;
            }
            const gpu::upload_allocation uploaded = gpu::upload(device, &kept.plan.params, sizeof(kept.plan.params));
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
            descriptor.entries.push_back(buffer_slot(gpu::shader_bindings::wireframe_edge_triangles,
                                                     gpu::binding_kind::storage_buffer,
                                                     kept.indices,
                                                     kept.plan.index_size,
                                                     kept.plan.index_offset));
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
            pass->dispatch(kept.plan.workgroups, 1, 1);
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
                      [&](const auto& entry)
                      {
                          const run& kept = entry.second;
                          if (!kept.owner.expired() && m_frame - kept.last_used < idle_frames)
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
        for (const auto& [key, kept] : m_runs)
        {
            device.destroy(kept.edges);
        }
        m_runs.clear();
        m_oversized.clear();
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
