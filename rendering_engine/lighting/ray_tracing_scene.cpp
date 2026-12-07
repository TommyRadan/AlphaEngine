// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file ray_tracing_scene.cpp
 * @brief @ref rendering_engine::ray_tracing_scene: a render world's
 *        acceleration structures, built at the head of each frame a
 *        ray-traced effect runs.
 */

#include <rendering_engine/lighting/ray_tracing_scene.hpp>

#include <algorithm>
#include <bit>

#include <assets/vertex.hpp>
#include <core/log.hpp>
#include <rendering_engine/mesh_proxy.hpp>
#include <rendering_engine/render_world.hpp>
#include <rendering_engine/resources/mesh_asset.hpp>

namespace rendering_engine
{
    bool ray_traceable(const mesh_proxy& proxy)
    {
        const mesh_description& source = proxy.source;
        if (!proxy.visible || !source.casts_shadow || source.overlay || !source.placed || source.instanced ||
            !proxy.joints.empty() || source.mesh == nullptr)
        {
            return false;
        }
        const mesh_asset& mesh = *source.mesh;
        switch (mesh.format)
        {
        case assets::vertex_format::position:
        case assets::vertex_format::position_uv:
        case assets::vertex_format::position_normal:
        case assets::vertex_format::position_color_normal:
        case assets::vertex_format::position_uv_normal:
        case assets::vertex_format::position_uv_normal_tangent:
            break;
        default:
            // Skinned records move on the GPU; a coloured record without a
            // normal is a line or a point; a custom one has no known position.
            return false;
        }
        return mesh.index_buffer.valid() && mesh.vertex_buffer.valid() && mesh.index_count >= 3 &&
               mesh.vertex_count != 0 && mesh.vertex_stride >= 3 * sizeof(float) && mesh.morph_target_count == 0;
    }

    uint32_t ray_tracing_instance_capacity(uint32_t instances) noexcept
    {
        return std::bit_ceil(std::max(instances, ray_tracing_min_instance_capacity));
    }

    ray_tracing_scene::ray_tracing_scene(gpu::device& device) : m_device(&device) {}

    ray_tracing_scene::~ray_tracing_scene()
    {
        for (auto& [key, entry] : m_geometries)
        {
            m_device->destroy(entry.structure);
        }
        if (m_top_level.valid())
        {
            m_device->destroy(m_top_level);
        }
    }

    gpu::acceleration_structure ray_tracing_scene::bottom_level(const std::shared_ptr<const mesh_asset>& mesh,
                                                                gpu::command_encoder& encoder,
                                                                uint64_t frame_index)
    {
        if (const auto found = m_geometries.find(mesh.get()); found != m_geometries.end())
        {
            found->second.last_used = frame_index;
            return found->second.structure;
        }
        // The full level: every pass draws a coarser one only where the
        // error stays under a pixel, which a shadow ray does not resolve.
        gpu::acceleration_structure_geometry triangles{};
        triangles.vertex_buffer = mesh->vertex_buffer;
        triangles.vertex_offset = static_cast<size_t>(std::max(mesh->base_vertex, 0)) * mesh->vertex_stride;
        triangles.vertex_stride = mesh->vertex_stride;
        triangles.vertex_count = mesh->vertex_count;
        triangles.index_buffer = mesh->index_buffer;
        triangles.index_offset = static_cast<size_t>(mesh->first_index) * sizeof(uint32_t);
        triangles.index_count = mesh->index_count - mesh->index_count % 3;
        triangles.index_type = gpu::index_format::uint32;
        gpu::acceleration_structure_descriptor descriptor{};
        descriptor.level = gpu::acceleration_structure_level::bottom;
        descriptor.geometries.push_back(triangles);
        descriptor.debug_name = "ray tracing geometry";
        const gpu::acceleration_structure structure = m_device->create_acceleration_structure(descriptor);
        // A geometry the device refuses is remembered too, so it is not
        // asked for again every frame; its instances are left out.
        geometry& entry = m_geometries[mesh.get()];
        entry.mesh = mesh;
        entry.structure = structure;
        entry.last_used = frame_index;
        if (structure.valid())
        {
            encoder.build_bottom_level(structure);
        }
        return structure;
    }

    void ray_tracing_scene::update(const render_world& world, gpu::command_encoder& encoder, uint64_t frame_index)
    {
        m_instances.clear();
        for (const mesh_proxy& proxy : world.meshes())
        {
            if (!ray_traceable(proxy))
            {
                continue;
            }
            const gpu::acceleration_structure structure = bottom_level(proxy.source.mesh, encoder, frame_index);
            if (!structure.valid())
            {
                continue;
            }
            gpu::acceleration_structure_instance instance{};
            instance.transform = gpu::instance_transform(proxy.world);
            instance.instance_id = static_cast<uint32_t>(m_instances.size()) & gpu::max_instance_id;
            // A shadow ray is blocked by either side of a triangle, as the
            // shadow maps render both.
            instance.flags = gpu::instance_cull_disable;
            instance.bottom_level = structure;
            m_instances.push_back(instance);
        }

        // Geometry no ray has seen for a while goes, with its structure.
        for (auto it = m_geometries.begin(); it != m_geometries.end();)
        {
            if (ray_tracing_geometry_stale(it->second.last_used, frame_index))
            {
                if (it->second.structure.valid())
                {
                    m_device->destroy(it->second.structure);
                }
                it = m_geometries.erase(it);
            }
            else
            {
                ++it;
            }
        }

        const auto count = static_cast<uint32_t>(m_instances.size());
        if (!m_top_level.valid() || count > m_capacity)
        {
            if (m_top_level.valid())
            {
                m_device->destroy(m_top_level);
            }
            m_capacity = ray_tracing_instance_capacity(count);
            gpu::acceleration_structure_descriptor descriptor{};
            descriptor.level = gpu::acceleration_structure_level::top;
            descriptor.max_instances = m_capacity;
            // Rebuilt every frame as the world moves.
            descriptor.flags = gpu::acceleration_structure_prefer_fast_build;
            descriptor.debug_name = "ray tracing scene";
            m_top_level = m_device->create_acceleration_structure(descriptor);
            m_built = false;
            if (!m_top_level.valid())
            {
                LOG_ERR("ray tracing scene: no top-level structure for %u instances", m_capacity);
                m_capacity = 0;
                return;
            }
        }
        encoder.build_top_level(m_top_level, m_instances);
        m_instance_count = count;
        m_built = true;
    }
} // namespace rendering_engine
