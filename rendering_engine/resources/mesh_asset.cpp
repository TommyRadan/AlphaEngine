// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/resources/mesh_asset.hpp>

#include <optional>
#include <utility>

#include <assets/mesh_data.hpp>
#include <assets/skin_bounds.hpp>
#include <rendering_engine/gpu/buffer.hpp>
#include <rendering_engine/gpu/device.hpp>

namespace rendering_engine
{
    mesh_asset::mesh_asset(gpu::device& device) : m_device{&device} {}

    mesh_asset::~mesh_asset()
    {
        if (arena != nullptr)
        {
            arena->free(allocation);
            return;
        }
        // Free in the reverse of the create order used by the cache, matching
        // the premade renderables' teardown. The engine releases every asset
        // handle before it destroys the device.
        if (index_buffer.valid())
        {
            m_device->destroy(index_buffer);
        }
        if (vertex_buffer.valid())
        {
            m_device->destroy(vertex_buffer);
        }
    }

    std::shared_ptr<mesh_asset> upload_mesh(gpu::device& device,
                                            const assets::mesh_data& data,
                                            assets::vertex_format format,
                                            std::string key,
                                            const std::shared_ptr<mesh_arena>& arena)
    {
        if (data.vertex_stride == 0 || data.vertex_bytes.size() < data.vertex_stride)
        {
            return nullptr;
        }

        auto asset = std::make_shared<mesh_asset>(device);
        asset->key = std::move(key);

        asset->vertex_stride = data.vertex_stride;
        asset->format = format;
        asset->vertex_count = static_cast<uint32_t>(data.vertex_bytes.size() / data.vertex_stride);

        // Object-space bounds for frustum culling: trust the builder's box
        // when it supplied one (an importer's record may not lead with the
        // position), otherwise derive it from the positions once here so
        // every renderable sharing this upload shares the box too.
        if (data.bounds.has_value())
        {
            asset->bounds = *data.bounds;
        }
        else if (const auto computed = data.compute_bounds(); computed.has_value())
        {
            asset->bounds = *computed;
        }

        // Skinned geometry moves away from its bind-pose box; the per-joint
        // boxes bound it under any palette.
        asset->joint_bounds = assets::compute_joint_bounds(data);

        // Indexed geometry goes into the arena when there is one: its draw
        // addresses it by base vertex and first index.
        if (arena != nullptr && !data.indices.empty())
        {
            const std::optional<mesh_arena_allocation> placed = arena->place(data.vertex_bytes.data(),
                                                                             data.vertex_bytes.size(),
                                                                             data.vertex_stride,
                                                                             data.indices.data(),
                                                                             data.indices.size());
            if (placed.has_value())
            {
                asset->arena = arena;
                asset->allocation = *placed;
                asset->vertex_buffer = arena->vertex_buffer(placed->page);
                asset->index_buffer = arena->index_buffer(placed->page);
                asset->base_vertex = static_cast<int32_t>(placed->vertices.offset / data.vertex_stride);
                asset->first_index = static_cast<uint32_t>(placed->indices.offset / sizeof(uint32_t));
                asset->index_count = static_cast<uint32_t>(data.indices.size());
                if (!data.lods.empty())
                {
                    asset->lods = data.lods;
                    asset->index_count = data.lods.front().index_count;
                }
                return asset;
            }
        }

        gpu::buffer_descriptor vertex_descriptor{};
        vertex_descriptor.size = data.vertex_bytes.size();
        vertex_descriptor.usage = gpu::buffer_usage_vertex;
        vertex_descriptor.initial_data = data.vertex_bytes.data();
        asset->vertex_buffer = device.create_buffer(vertex_descriptor);

        if (!data.indices.empty())
        {
            gpu::buffer_descriptor index_descriptor{};
            index_descriptor.size = data.indices.size() * sizeof(uint32_t);
            index_descriptor.usage = gpu::buffer_usage_index;
            index_descriptor.initial_data = data.indices.data();
            asset->index_buffer = device.create_buffer(index_descriptor);
            asset->index_count = static_cast<uint32_t>(data.indices.size());
            if (!data.lods.empty())
            {
                asset->lods = data.lods;
                asset->index_count = data.lods.front().index_count;
            }
        }
        return asset;
    }
} // namespace rendering_engine
