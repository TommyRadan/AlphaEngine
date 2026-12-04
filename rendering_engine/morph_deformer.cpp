// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/morph_deformer.hpp>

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
#include <rendering_engine/mesh_proxy.hpp>
#include <rendering_engine/resources/mesh_asset.hpp>

namespace
{
    namespace gpu = rendering_engine::gpu;

    // Invocations per workgroup of the kernel (numthreads in morph.hlsl).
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
    bool morph_deformer::ensure_pipeline(gpu::device& device)
    {
        if (m_pipeline_tried)
        {
            return m_pipeline.valid();
        }
        m_pipeline_tried = true;
        if (!device.features().compute)
        {
            LOG_WRN("morph targets: the device has no compute; morphed meshes draw their base shape");
            return false;
        }
        gpu::shader_module_descriptor shader{};
        shader.stage = gpu::shader_stage::compute;
        shader.code = gpu::compile_library_shader(
            "passes/morph.hlsl", gpu::shader_stage::compute, {}, device.shader_code_target());
        m_shader = device.create_shader_module(shader);

        const auto entry = [](uint32_t binding, gpu::binding_kind kind)
        {
            gpu::bind_group_layout_entry value{binding, kind};
            value.stages = gpu::shader_stages_compute;
            return value;
        };
        gpu::bind_group_layout_descriptor layout{};
        auto params = entry(gpu::shader_bindings::morph_params, gpu::binding_kind::uniform_buffer);
        params.has_dynamic_offset = true;
        layout.entries.push_back(params);
        for (const uint32_t binding : {gpu::shader_bindings::morph_base,
                                       gpu::shader_bindings::morph_offsets,
                                       gpu::shader_bindings::morph_weights,
                                       gpu::shader_bindings::morph_output})
        {
            layout.entries.push_back(entry(binding, gpu::binding_kind::storage_buffer));
        }
        m_layout = device.create_bind_group_layout(layout);

        gpu::compute_pipeline_descriptor pipeline{};
        pipeline.bind_group_layouts.push_back(m_layout);
        pipeline.compute_shader = m_shader;
        m_pipeline = device.create_compute_pipeline(pipeline);
        if (!m_pipeline.valid())
        {
            LOG_ERR("morph targets: the morph kernel could not be built; morphed meshes draw their base shape");
        }
        return m_pipeline.valid();
    }

    gpu::buffer
    morph_deformer::prepare(gpu::device& device, uint32_t slot, uint32_t generation, const mesh_proxy& proxy)
    {
        const mesh_asset* geometry = proxy.source.mesh.get();
        if (geometry == nullptr || geometry->morph_target_count == 0 || !geometry->morph_offsets.valid() ||
            geometry->vertex_count == 0 || geometry->vertex_stride % sizeof(uint32_t) != 0)
        {
            return {};
        }
        // The weights that move a target; with none the geometry is drawn as
        // it is.
        const std::size_t first_weight = m_weights.size();
        const std::size_t targets = std::min<std::size_t>(proxy.morph_weights.size(), geometry->morph_target_count);
        for (std::size_t t = 0; t < targets; ++t)
        {
            if (proxy.morph_weights[t] != 0.0f)
            {
                m_weights.push_back(gpu_morph_weight{static_cast<uint32_t>(t), proxy.morph_weights[t]});
            }
        }
        const std::size_t weight_count = m_weights.size() - first_weight;
        if (weight_count == 0 || !ensure_pipeline(device))
        {
            m_weights.resize(first_weight);
            return {};
        }

        if (slot >= m_entries.size())
        {
            m_entries.resize(static_cast<std::size_t>(slot) + 1);
        }
        entry& target = m_entries[slot];
        if (target.generation != generation)
        {
            release(device, target);
            target = entry{};
            target.generation = generation;
        }

        // The stream holds a copy of the geometry's records; a new geometry
        // needs one of its size, and to be written whatever its weights.
        const std::size_t size = static_cast<std::size_t>(geometry->vertex_count) * geometry->vertex_stride;
        if (target.source != geometry->vertex_buffer || target.offsets != geometry->morph_offsets ||
            target.output_size != size)
        {
            if (target.output.valid() && target.output_size != size)
            {
                release(device, target);
                target.generation = generation;
            }
            target.source = geometry->vertex_buffer;
            target.offsets = geometry->morph_offsets;
            target.written = false;
            if (target.group.valid())
            {
                device.destroy(target.group);
                target.group = {};
            }
        }
        if (!target.output.valid())
        {
            gpu::buffer_descriptor descriptor{};
            descriptor.size = size;
            descriptor.usage = gpu::buffer_usage_storage | gpu::buffer_usage_vertex;
            descriptor.hint = gpu::buffer_usage_hint::static_data;
            target.output = device.create_buffer(descriptor);
            if (!target.output.valid())
            {
                m_weights.resize(first_weight);
                return {};
            }
            device.set_debug_name(target.output, "morphed vertices");
            target.output_size = size;
            target.written = false;
        }

        if (target.written && target.written_revision == proxy.morph_revision)
        {
            // Unchanged since the stream was written: it already holds this
            // frame's shape.
            m_weights.resize(first_weight);
            return target.output;
        }
        dispatch queued{};
        queued.slot = slot;
        queued.params.vertex_count = geometry->vertex_count;
        queued.params.stride_words = geometry->vertex_stride / static_cast<uint32_t>(sizeof(uint32_t));
        queued.params.first_weight = static_cast<uint32_t>(first_weight);
        queued.params.weight_count = static_cast<uint32_t>(weight_count);
        m_dispatches.push_back(queued);
        target.written = true;
        target.written_revision = proxy.morph_revision;
        return target.output;
    }

    bool morph_deformer::upload(gpu::device& device)
    {
        if (m_dispatches.empty())
        {
            m_weights.clear();
            return true;
        }
        const auto fail = [this]()
        {
            for (const dispatch& queued : m_dispatches)
            {
                m_entries[queued.slot].written = false;
            }
            m_dispatches.clear();
            m_weights.clear();
            return false;
        };

        // The frame's weights, in a buffer grown with headroom; a dynamic
        // one keeps a copy per frame in flight, so this frame's write does
        // not race a frame still reading.
        if (!m_weights_buffer.valid() || m_weights_capacity < m_weights.size())
        {
            if (m_weights_buffer.valid())
            {
                device.destroy(m_weights_buffer);
            }
            const std::size_t grown = std::max<std::size_t>({m_weights.size() + m_weights.size() / 2, 64});
            gpu::buffer_descriptor descriptor{};
            descriptor.size = grown * sizeof(gpu_morph_weight);
            descriptor.usage = gpu::buffer_usage_storage | gpu::buffer_usage_copy_dst;
            descriptor.hint = gpu::buffer_usage_hint::dynamic_data;
            m_weights_buffer = device.create_buffer(descriptor);
            m_weights_capacity = m_weights_buffer.valid() ? grown : 0;
            if (!m_weights_buffer.valid())
            {
                return fail();
            }
        }
        device.write_buffer(m_weights_buffer, m_weights.data(), m_weights.size() * sizeof(gpu_morph_weight), 0);
        m_weights.clear();

        for (dispatch& queued : m_dispatches)
        {
            const gpu::upload_allocation uploaded = gpu::upload(device, &queued.params, sizeof(queued.params));
            if (!uploaded.valid())
            {
                return fail();
            }
            queued.params_offset = uploaded.dynamic_offset();

            entry& target = m_entries[queued.slot];
            if (!target.group.valid() || target.group_weights != m_weights_buffer ||
                target.group_upload != device.upload_buffer())
            {
                if (target.group.valid())
                {
                    device.destroy(target.group);
                }
                gpu::bind_group_descriptor descriptor{};
                descriptor.layout = m_layout;
                descriptor.entries.push_back(buffer_slot(gpu::shader_bindings::morph_params,
                                                         gpu::binding_kind::uniform_buffer,
                                                         device.upload_buffer(),
                                                         sizeof(gpu_morph_params)));
                descriptor.entries.push_back(
                    buffer_slot(gpu::shader_bindings::morph_base, gpu::binding_kind::storage_buffer, target.source));
                descriptor.entries.push_back(buffer_slot(
                    gpu::shader_bindings::morph_offsets, gpu::binding_kind::storage_buffer, target.offsets));
                descriptor.entries.push_back(buffer_slot(
                    gpu::shader_bindings::morph_weights, gpu::binding_kind::storage_buffer, m_weights_buffer));
                descriptor.entries.push_back(
                    buffer_slot(gpu::shader_bindings::morph_output, gpu::binding_kind::storage_buffer, target.output));
                target.group = device.create_bind_group(descriptor);
                target.group_weights = m_weights_buffer;
                target.group_upload = device.upload_buffer();
                if (!target.group.valid())
                {
                    return fail();
                }
            }
        }
        return true;
    }

    void morph_deformer::record(gpu::command_encoder& encoder)
    {
        if (m_dispatches.empty())
        {
            return;
        }
        // Every proxy writes a stream of its own, so the dispatches share one
        // compute pass; the passes that draw the streams come after it.
        encoder.push_debug_group("morph targets");
        auto pass = encoder.begin_compute_pass();
        pass->set_pipeline(m_pipeline);
        for (const dispatch& queued : m_dispatches)
        {
            const entry& target = m_entries[queued.slot];
            pass->set_bind_group(0, target.group, {&queued.params_offset, 1});
            pass->dispatch((queued.params.vertex_count + workgroup_size - 1) / workgroup_size, 1, 1);
        }
        pass->end();
        encoder.pop_debug_group();
        m_dispatches.clear();
    }

    void morph_deformer::release_slot(gpu::device& device, uint32_t slot)
    {
        if (slot < m_entries.size())
        {
            release(device, m_entries[slot]);
            m_entries[slot] = entry{};
        }
    }

    void morph_deformer::release(gpu::device& device)
    {
        for (entry& slot : m_entries)
        {
            release(device, slot);
        }
        m_entries.clear();
        m_dispatches.clear();
        m_weights.clear();
        if (m_weights_buffer.valid())
        {
            device.destroy(m_weights_buffer);
            m_weights_buffer = {};
            m_weights_capacity = 0;
        }
        if (m_pipeline.valid())
        {
            device.destroy(m_pipeline);
            m_pipeline = {};
        }
        if (m_layout.valid())
        {
            device.destroy(m_layout);
            m_layout = {};
        }
        if (m_shader.valid())
        {
            device.destroy(m_shader);
            m_shader = {};
        }
        m_pipeline_tried = false;
    }

    void morph_deformer::release(gpu::device& device, entry& slot)
    {
        if (slot.group.valid())
        {
            device.destroy(slot.group);
            slot.group = {};
        }
        if (slot.output.valid())
        {
            device.destroy(slot.output);
            slot.output = {};
        }
        slot.output_size = 0;
        slot.written = false;
    }
} // namespace rendering_engine
