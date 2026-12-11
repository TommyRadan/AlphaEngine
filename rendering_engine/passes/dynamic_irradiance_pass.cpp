// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/passes/dynamic_irradiance_pass.hpp>

#include <algorithm>
#include <bit>
#include <span>
#include <unordered_set>

#include <core/log.hpp>
#include <rendering_engine/gpu/bind_group.hpp>
#include <rendering_engine/gpu/command_encoder.hpp>
#include <rendering_engine/gpu/device.hpp>
#include <rendering_engine/gpu/pipeline.hpp>
#include <rendering_engine/gpu/shader.hpp>
#include <rendering_engine/gpu/shader_compiler.hpp>
#include <rendering_engine/gpu/texture.hpp>
#include <rendering_engine/lighting/baked_lighting.hpp>
#include <rendering_engine/lighting/ray_tracing_scene.hpp>
#include <rendering_engine/render_feature_plan.hpp>

namespace
{
    namespace gpu = rendering_engine::gpu;

    constexpr std::size_t params_size = rendering_engine::dynamic_irradiance_param_floats * sizeof(float);

    gpu::bind_group_layout_entry compute_entry(uint32_t binding, gpu::binding_kind kind)
    {
        gpu::bind_group_layout_entry entry{binding, kind};
        entry.stages = gpu::shader_stages_compute;
        if (kind == gpu::binding_kind::uniform_buffer)
        {
            entry.has_dynamic_offset = true;
        }
        if (kind == gpu::binding_kind::storage_texture)
        {
            // The probes are read, blended and written back.
            entry.storage_format = gpu::texture_format::rgba16_float;
            entry.storage_access_mode = gpu::storage_access::read_write;
            entry.dimension = gpu::texture_dimension::d2_array;
        }
        return entry;
    }

    gpu::binding_value buffer_slot(uint32_t binding, gpu::buffer buffer)
    {
        gpu::binding_value value{};
        value.binding = binding;
        value.kind = gpu::binding_kind::storage_buffer;
        value.buffer_value = buffer;
        return value;
    }
} // namespace

namespace rendering_engine
{
    dynamic_irradiance_pass::dynamic_irradiance_pass(gpu::device& device, uint32_t probe_budget)
        : m_device(&device), m_budget(std::clamp(probe_budget, 1u, max_dynamic_irradiance_budget))
    {
        auto& gpu = *m_device;
        if (!plan_render_features(gpu).runs(render_feature::dynamic_irradiance))
        {
            return;
        }
        gpu::shader_module_descriptor shader_descriptor{};
        shader_descriptor.stage = gpu::shader_stage::compute;
        shader_descriptor.code = gpu::compile_library_shader(
            "passes/dynamic_irradiance.hlsl", gpu::shader_stage::compute, {}, gpu.shader_code_target());
        m_shader = gpu.create_shader_module(shader_descriptor);

        gpu::bind_group_layout_descriptor layout_descriptor{};
        layout_descriptor.entries = {compute_entry(0, gpu::binding_kind::uniform_buffer),
                                     compute_entry(1, gpu::binding_kind::acceleration_structure),
                                     compute_entry(2, gpu::binding_kind::storage_buffer),
                                     compute_entry(3, gpu::binding_kind::storage_buffer),
                                     compute_entry(4, gpu::binding_kind::storage_buffer),
                                     compute_entry(5, gpu::binding_kind::storage_texture)};
        m_layout = gpu.create_bind_group_layout(layout_descriptor);

        gpu::compute_pipeline_descriptor pipeline_descriptor{};
        pipeline_descriptor.compute_shader = m_shader;
        pipeline_descriptor.bind_group_layouts.push_back(m_layout);
        m_pipeline = gpu.create_compute_pipeline(pipeline_descriptor);
        m_supported = m_pipeline.valid();
        if (!m_supported)
        {
            LOG_ERR("dynamic irradiance: the pipeline could not be made; the dynamic volumes keep blank probes");
        }
    }

    dynamic_irradiance_pass::~dynamic_irradiance_pass()
    {
        auto& gpu = *m_device;
        release_group();
        if (m_light_buffer.valid())
        {
            gpu.destroy(m_light_buffer);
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

    void dynamic_irradiance_pass::release_group()
    {
        if (m_group.valid())
        {
            m_device->destroy(m_group);
        }
        m_group = {};
        m_bound_scene = {};
        m_bound_surfaces = {};
        m_bound_normals = {};
        m_bound_atlas = {};
    }

    bool dynamic_irradiance_pass::reserve_lights(uint32_t count)
    {
        // At least one record, so the slot always has a buffer.
        count = std::max(count, 1u);
        if (count <= m_light_capacity && m_light_buffer.valid())
        {
            return true;
        }
        release_group();
        if (m_light_buffer.valid())
        {
            m_device->destroy(m_light_buffer);
        }
        m_light_capacity = std::bit_ceil(std::max(count, 8u));
        gpu::buffer_descriptor descriptor{};
        descriptor.size = static_cast<size_t>(m_light_capacity) * sizeof(traced_light);
        descriptor.usage = gpu::buffer_usage_storage | gpu::buffer_usage_copy_dst;
        descriptor.hint = gpu::buffer_usage_hint::dynamic_data;
        m_light_buffer = m_device->create_buffer(descriptor);
        if (!m_light_buffer.valid())
        {
            m_light_capacity = 0;
            return false;
        }
        m_device->set_debug_name(m_light_buffer, "dynamic irradiance lights");
        return true;
    }

    bool dynamic_irradiance_pass::bind(gpu::acceleration_structure scene,
                                       gpu::buffer surfaces,
                                       gpu::buffer normals,
                                       gpu::texture atlas)
    {
        if (m_group.valid() && scene == m_bound_scene && surfaces == m_bound_surfaces && normals == m_bound_normals &&
            atlas == m_bound_atlas)
        {
            return true;
        }
        release_group();
        gpu::bind_group_descriptor descriptor{};
        descriptor.layout = m_layout;
        gpu::binding_value params{};
        params.binding = 0;
        params.kind = gpu::binding_kind::uniform_buffer;
        params.buffer_value = m_device->upload_buffer();
        params.size = params_size;
        descriptor.entries.push_back(params);
        gpu::binding_value scene_slot{};
        scene_slot.binding = 1;
        scene_slot.kind = gpu::binding_kind::acceleration_structure;
        scene_slot.acceleration_structure_value = scene;
        descriptor.entries.push_back(scene_slot);
        descriptor.entries.push_back(buffer_slot(2, surfaces));
        descriptor.entries.push_back(buffer_slot(3, normals));
        descriptor.entries.push_back(buffer_slot(4, m_light_buffer));
        gpu::binding_value probes{};
        probes.binding = 5;
        probes.kind = gpu::binding_kind::storage_texture;
        probes.texture_value = atlas;
        descriptor.entries.push_back(probes);
        m_group = m_device->create_bind_group(descriptor);
        if (!m_group.valid())
        {
            return false;
        }
        m_bound_scene = scene;
        m_bound_surfaces = surfaces;
        m_bound_normals = normals;
        m_bound_atlas = atlas;
        return true;
    }

    void dynamic_irradiance_pass::prepare(const frame_context& ctx)
    {
        m_dispatches.clear();
        // Once a frame, in the first view that runs it.
        if (!m_supported || ctx.frame_index == m_last_frame)
        {
            return;
        }
        const dynamic_irradiance_data* data = ctx.resources->find(frame_resources::dynamic_irradiance);
        if (data == nullptr || data->baked == nullptr || data->scene == nullptr)
        {
            return;
        }
        const std::vector<dynamic_irradiance_slot>& slots = data->baked->dynamic_volumes();
        const gpu::acceleration_structure scene = data->scene->top_level();
        const gpu::buffer surfaces = data->scene->surfaces();
        const gpu::buffer normals = data->scene->normals();
        const gpu::texture atlas = data->baked->data().atlas;
        if (slots.empty() || !scene.valid() || !surfaces.valid() || !normals.valid() || !atlas.valid())
        {
            return;
        }

        m_lights.clear();
        pack_traced_lights(ctx.lights, m_lights);
        if (m_lights.size() > max_dynamic_irradiance_lights)
        {
            m_lights.resize(max_dynamic_irradiance_lights);
        }
        if (!reserve_lights(static_cast<uint32_t>(m_lights.size())))
        {
            return;
        }
        if (!m_lights.empty())
        {
            m_device->write_buffer(m_light_buffer, m_lights.data(), m_lights.size() * sizeof(traced_light));
        }
        if (!bind(scene, surfaces, normals, atlas))
        {
            return;
        }

        const core::math::vec3 ambient = traced_ambient(ctx.lights);
        // A seed of its own each frame, so the rays turn from frame to frame.
        const auto seed = static_cast<uint32_t>(ctx.frame_index * 2654435761ull);
        const uint32_t share = share_probe_budget(m_budget, slots.size());
        std::unordered_set<const void*> seen;
        for (const dynamic_irradiance_slot& slot : slots)
        {
            seen.insert(slot.key);
            volume_state& state = m_volumes[slot.key];
            // A page uploaded again holds blank probes: they start over.
            if (state.uploads != slot.uploads)
            {
                state.schedule.reset();
                state.uploads = slot.uploads;
            }
            const uint32_t probes = slot.counts[0] * slot.counts[1] * slot.counts[2];
            const probe_batch batch = state.schedule.next(probes, share);
            if (batch.count == 0)
            {
                continue;
            }
            const auto params =
                pack_dynamic_irradiance_params(slot, batch, seed, static_cast<uint32_t>(m_lights.size()), ambient);
            m_dispatches.push_back(
                dispatch{gpu::upload(*m_device, params.data(), params_size).dynamic_offset(), batch.count});
        }
        for (auto it = m_volumes.begin(); it != m_volumes.end();)
        {
            it = seen.contains(it->first) ? std::next(it) : m_volumes.erase(it);
        }
        if (m_dispatches.empty())
        {
            return;
        }
        m_last_frame = ctx.frame_index;
        ctx.resources->publish(frame_resources::dynamic_irradiance_probes, atlas);
    }

    void dynamic_irradiance_pass::record(gpu::command_encoder& encoder, const frame_context& /*ctx*/)
    {
        if (m_dispatches.empty())
        {
            return;
        }
        auto pass = encoder.begin_compute_pass();
        pass->set_pipeline(m_pipeline);
        for (const dispatch& entry : m_dispatches)
        {
            pass->set_bind_group(0, m_group, {&entry.params_offset, 1});
            pass->dispatch(entry.probes, 1, 1);
        }
        pass->end();
    }
} // namespace rendering_engine
