// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/lighting/global_distance_field_volume.hpp>

#include <algorithm>
#include <cstdint>
#include <cstring>

#include <core/log.hpp>
#include <core/math/aabb.hpp>
#include <rendering_engine/gpu/bind_group.hpp>
#include <rendering_engine/gpu/command_encoder.hpp>
#include <rendering_engine/gpu/device.hpp>
#include <rendering_engine/gpu/pipeline.hpp>
#include <rendering_engine/gpu/shader.hpp>
#include <rendering_engine/gpu/shader_compiler.hpp>
#include <rendering_engine/gpu/texture.hpp>
#include <rendering_engine/mesh_proxy.hpp>
#include <rendering_engine/render_feature_plan.hpp>
#include <rendering_engine/render_world.hpp>
#include <rendering_engine/resources/mesh_asset.hpp>

namespace rendering_engine
{
    namespace
    {
        // A chunk the kernel composes, std430: its world chunk and level,
        // and the run of its instances in the list.
        struct gpu_chunk
        {
            std::array<int32_t, 4> chunk{};
            std::array<uint32_t, 4> run{};
        };
        static_assert(sizeof(gpu_chunk) == 32, "a chunk mirrors the kernel's std430 struct");

        // The kernel's parameters for one level's dispatch.
        struct gpu_level_params
        {
            float voxel{0.0f};
            float reach{0.0f};
            uint32_t first_chunk{0};
            uint32_t pad{0};
        };

        uint64_t fnv1a(uint64_t hash, const void* data, std::size_t size) noexcept
        {
            const auto* bytes = static_cast<const unsigned char*>(data);
            for (std::size_t i = 0; i < size; ++i)
            {
                hash ^= bytes[i];
                hash *= 1099511628211ull;
            }
            return hash;
        }

        // Whether the global field takes @p proxy: a visible, placed scene
        // mesh, not instanced, skinned or morphed, whose mesh has a field.
        bool composed(const mesh_proxy& proxy)
        {
            const mesh_description& source = proxy.source;
            return proxy.visible && !source.overlay && source.placed && !source.instanced && proxy.joints.empty() &&
                   source.mesh != nullptr && source.mesh->distance_field != nullptr &&
                   source.mesh->morph_target_count == 0;
        }

        gpu::bind_group_layout_entry
        entry_of(uint32_t binding, gpu::binding_kind kind, gpu::texture_format storage = gpu::texture_format::r32_float)
        {
            gpu::bind_group_layout_entry entry{binding, kind};
            entry.stages = gpu::shader_stages_compute;
            if (kind == gpu::binding_kind::uniform_buffer)
            {
                entry.has_dynamic_offset = true;
            }
            if (kind == gpu::binding_kind::storage_texture)
            {
                entry.storage_format = storage;
                entry.storage_access_mode = gpu::storage_access::write_only;
                entry.dimension = gpu::texture_dimension::d3;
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

    std::array<float, global_distance_field_param_floats>
    pack_global_distance_field_params(const global_distance_field_data& data) noexcept
    {
        std::array<float, global_distance_field_param_floats> params{};
        for (uint32_t level = 0; level < global_distance_field_levels; ++level)
        {
            for (std::size_t i = 0; i < 4; ++i)
            {
                params[level * 4 + i] = data.windows[level][i];
            }
            float* info = params.data() + 4 * global_distance_field_levels + level * 4;
            info[0] = level_reach(level);
            info[1] = (data.ready & (1u << level)) != 0 ? 1.0f : 0.0f;
        }
        return params;
    }

    global_distance_field_volume::global_distance_field_volume(gpu::device& device, uint32_t brick_capacity)
        : m_device(&device), m_atlas(std::make_unique<distance_field_atlas>(device, brick_capacity))
    {
        if (!plan_render_features(device).runs(render_feature::distance_fields) || !m_atlas->valid())
        {
            return;
        }
        for (gpu::texture& level : m_data.levels)
        {
            gpu::texture_descriptor descriptor{};
            descriptor.dimension = gpu::texture_dimension::d3;
            descriptor.format = gpu::texture_format::r32_float;
            descriptor.width = global_distance_field_resolution;
            descriptor.height = global_distance_field_resolution;
            descriptor.depth = global_distance_field_resolution;
            descriptor.min_filter = gpu::filter_mode::nearest;
            descriptor.mag_filter = gpu::filter_mode::nearest;
            descriptor.usage = gpu::texture_usage_sampled | gpu::texture_usage_storage;
            level = device.create_texture(descriptor);
            if (!level.valid())
            {
                return;
            }
            device.set_debug_name(level, "global distance field");
        }
        for (gpu::texture& level : m_data.instances)
        {
            gpu::texture_descriptor descriptor{};
            descriptor.dimension = gpu::texture_dimension::d3;
            descriptor.format = gpu::texture_format::r32_uint;
            descriptor.width = global_distance_field_resolution;
            descriptor.height = global_distance_field_resolution;
            descriptor.depth = global_distance_field_resolution;
            descriptor.min_filter = gpu::filter_mode::nearest;
            descriptor.mag_filter = gpu::filter_mode::nearest;
            descriptor.usage = gpu::texture_usage_sampled | gpu::texture_usage_storage;
            level = device.create_texture(descriptor);
            if (!level.valid())
            {
                return;
            }
            device.set_debug_name(level, "global distance field instances");
        }

        gpu::shader_module_descriptor shader{};
        shader.stage = gpu::shader_stage::compute;
        shader.code = gpu::compile_library_shader(
            "passes/global_distance_field.hlsl", gpu::shader_stage::compute, {}, device.shader_code_target());
        m_shader = device.create_shader_module(shader);
        gpu::bind_group_layout_descriptor layout{};
        layout.entries = {entry_of(0, gpu::binding_kind::uniform_buffer),
                          entry_of(1, gpu::binding_kind::storage_buffer),
                          entry_of(2, gpu::binding_kind::storage_buffer),
                          entry_of(3, gpu::binding_kind::storage_buffer),
                          entry_of(4, gpu::binding_kind::storage_buffer),
                          entry_of(5, gpu::binding_kind::storage_buffer),
                          entry_of(6, gpu::binding_kind::storage_buffer),
                          entry_of(7, gpu::binding_kind::storage_texture),
                          entry_of(8, gpu::binding_kind::storage_texture, gpu::texture_format::r32_uint)};
        m_layout = device.create_bind_group_layout(layout);
        if (m_shader.valid() && m_layout.valid())
        {
            gpu::compute_pipeline_descriptor pipeline{};
            pipeline.compute_shader = m_shader;
            pipeline.bind_group_layouts.push_back(m_layout);
            m_pipeline = device.create_compute_pipeline(pipeline);
        }
        m_supported = m_pipeline.valid();
        if (!m_supported)
        {
            LOG_WRN("global distance field: its kernel could not be built; the field stays empty");
        }
    }

    global_distance_field_volume::~global_distance_field_volume()
    {
        release_groups();
        auto& gpu = *m_device;
        for (gpu::buffer buffer : {m_instance_buffer, m_list_buffer, m_chunk_buffer})
        {
            if (buffer.valid())
            {
                gpu.destroy(buffer);
            }
        }
        for (const auto& textures : {m_data.levels, m_data.instances})
        {
            for (gpu::texture level : textures)
            {
                if (level.valid())
                {
                    gpu.destroy(level);
                }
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

    void global_distance_field_volume::release_groups()
    {
        for (gpu::bind_group& group : m_groups)
        {
            if (group.valid())
            {
                m_device->destroy(group);
                group = {};
            }
        }
    }

    bool global_distance_field_volume::reserve(gpu::buffer& buffer,
                                               std::size_t& capacity,
                                               std::size_t size,
                                               const char* name)
    {
        if (buffer.valid() && capacity >= size)
        {
            return false;
        }
        if (buffer.valid())
        {
            m_device->destroy(buffer);
        }
        capacity = std::max<std::size_t>({size, capacity * 2, 256});
        gpu::buffer_descriptor descriptor{};
        descriptor.size = capacity;
        descriptor.usage = gpu::buffer_usage_storage;
        descriptor.hint = gpu::buffer_usage_hint::dynamic_data;
        buffer = m_device->create_buffer(descriptor);
        if (buffer.valid())
        {
            m_device->set_debug_name(buffer, name);
        }
        else
        {
            capacity = 0;
        }
        return true;
    }

    std::size_t global_distance_field_volume::memory_bytes() const noexcept
    {
        constexpr std::size_t level_bytes = static_cast<std::size_t>(global_distance_field_resolution) *
                                            global_distance_field_resolution * global_distance_field_resolution *
                                            sizeof(float);
        // A distance and an instance a cell.
        return 2 * level_bytes * global_distance_field_levels + m_atlas->memory_bytes() + m_instance_capacity +
               m_list_capacity + m_chunk_capacity;
    }

    void global_distance_field_volume::update(const render_world& world,
                                              const core::math::vec3& camera,
                                              gpu::command_encoder& encoder)
    {
        if (!m_supported)
        {
            return;
        }
        m_atlas->collect();

        // The frame's instances: each placed, rigid proxy whose mesh has a
        // field, keyed by its handle and revised by its placement and field.
        m_instances.clear();
        m_planned.clear();
        const std::span<const mesh_proxy> proxies = world.meshes();
        for (std::size_t position = 0; position < proxies.size(); ++position)
        {
            const mesh_proxy& proxy = proxies[position];
            if (!composed(proxy))
            {
                continue;
            }
            const std::optional<uint32_t> record = m_atlas->place(proxy.source.mesh);
            if (!record.has_value())
            {
                continue;
            }
            const mesh_proxy_handle handle = world.mesh_at(position);
            distance_field_instance planned{};
            planned.key = (static_cast<uint64_t>(handle.generation) << 32u) | handle.index;
            const assets::mesh_distance_field* field = proxy.source.mesh->distance_field.get();
            uint64_t revision = fnv1a(1469598103934665603ull, proxy.world.m, sizeof(proxy.world.m));
            const auto field_address = reinterpret_cast<std::uintptr_t>(field);
            revision = fnv1a(revision, &field_address, sizeof(field_address));
            planned.revision = fnv1a(revision, &*record, sizeof(uint32_t));
            planned.bounds = distance_field_world_bounds(*field, proxy.world);
            m_planned.push_back(planned);
            gpu_distance_field_instance packed = pack_distance_field_instance(proxy.world, *record);
            packed.proxy = handle.index + 1;
            m_instances.push_back(packed);
        }

        m_plan.update(camera, m_planned);
        m_data.ready = 0;
        for (uint32_t level = 0; level < global_distance_field_levels; ++level)
        {
            const core::math::aabb first = chunk_bounds(m_plan.window(level), level);
            m_data.windows[level] = {first.min.x, first.min.y, first.min.z, level_voxel(level)};
            if (m_plan.ready(level))
            {
                m_data.ready |= 1u << level;
            }
        }
        const std::vector<distance_field_chunk_update>& updates = m_plan.updates();
        if (updates.empty())
        {
            return;
        }

        // The chunks, ordered by level as the plan picks them, their lists
        // and the instances, into buffers the groups name.
        std::vector<gpu_chunk> chunks;
        chunks.reserve(updates.size());
        std::array<uint32_t, global_distance_field_levels> first_chunk{};
        std::array<uint32_t, global_distance_field_levels> chunk_count{};
        for (const distance_field_chunk_update& update : updates)
        {
            if (chunk_count[update.level] == 0)
            {
                first_chunk[update.level] = static_cast<uint32_t>(chunks.size());
            }
            ++chunk_count[update.level];
            gpu_chunk chunk{};
            chunk.chunk = {update.chunk.x, update.chunk.y, update.chunk.z, static_cast<int32_t>(update.level)};
            chunk.run = {update.first_instance, update.instance_count, 0, 0};
            chunks.push_back(chunk);
        }
        std::vector<uint32_t> list = m_plan.instance_list();
        if (list.empty())
        {
            list.push_back(0);
        }
        if (m_instances.empty())
        {
            m_instances.emplace_back();
        }
        bool remade = false;
        remade |= reserve(m_instance_buffer,
                          m_instance_capacity,
                          m_instances.size() * sizeof(gpu_distance_field_instance),
                          "global distance field instances");
        remade |=
            reserve(m_list_buffer, m_list_capacity, list.size() * sizeof(uint32_t), "global distance field lists");
        remade |= reserve(
            m_chunk_buffer, m_chunk_capacity, chunks.size() * sizeof(gpu_chunk), "global distance field chunks");
        if (!m_instance_buffer.valid() || !m_list_buffer.valid() || !m_chunk_buffer.valid())
        {
            m_plan.reset();
            return;
        }
        if (remade || !m_groups[0].valid())
        {
            release_groups();
            for (uint32_t level = 0; level < global_distance_field_levels; ++level)
            {
                gpu::bind_group_descriptor descriptor{};
                descriptor.layout = m_layout;
                gpu::binding_value params{};
                params.binding = 0;
                params.kind = gpu::binding_kind::uniform_buffer;
                params.buffer_value = m_device->upload_buffer();
                params.size = sizeof(gpu_level_params);
                descriptor.entries.push_back(params);
                descriptor.entries.push_back(buffer_slot(1, m_chunk_buffer));
                descriptor.entries.push_back(buffer_slot(2, m_list_buffer));
                descriptor.entries.push_back(buffer_slot(3, m_instance_buffer));
                descriptor.entries.push_back(buffer_slot(4, m_atlas->records()));
                descriptor.entries.push_back(buffer_slot(5, m_atlas->tables()));
                descriptor.entries.push_back(buffer_slot(6, m_atlas->bricks()));
                gpu::binding_value target{};
                target.binding = 7;
                target.kind = gpu::binding_kind::storage_texture;
                target.texture_value = m_data.levels[level];
                descriptor.entries.push_back(target);
                gpu::binding_value nearest{};
                nearest.binding = 8;
                nearest.kind = gpu::binding_kind::storage_texture;
                nearest.texture_value = m_data.instances[level];
                descriptor.entries.push_back(nearest);
                m_groups[level] = m_device->create_bind_group(descriptor);
            }
        }
        m_device->write_buffer(
            m_instance_buffer, m_instances.data(), m_instances.size() * sizeof(gpu_distance_field_instance));
        m_device->write_buffer(m_list_buffer, list.data(), list.size() * sizeof(uint32_t));
        m_device->write_buffer(m_chunk_buffer, chunks.data(), chunks.size() * sizeof(gpu_chunk));

        std::vector<gpu::texture_state_use> uses;
        uses.reserve(2 * m_data.levels.size());
        for (const gpu::texture level : m_data.levels)
        {
            uses.push_back({level, gpu::resource_state::storage});
        }
        for (const gpu::texture level : m_data.instances)
        {
            uses.push_back({level, gpu::resource_state::storage});
        }
        encoder.enter_states(uses);
        for (uint32_t level = 0; level < global_distance_field_levels; ++level)
        {
            if (chunk_count[level] == 0 || !m_groups[level].valid())
            {
                continue;
            }
            const gpu_level_params params{level_voxel(level), level_reach(level), first_chunk[level], 0};
            const uint32_t offset = gpu::upload(*m_device, &params, sizeof(params)).dynamic_offset();
            auto pass = encoder.begin_compute_pass();
            pass->set_pipeline(m_pipeline);
            pass->set_bind_group(0, m_groups[level], {&offset, 1});
            // A workgroup covers half a chunk (global_distance_field.hlsl).
            pass->dispatch(chunk_count[level], 2, 1);
            pass->end();
        }
    }
} // namespace rendering_engine
