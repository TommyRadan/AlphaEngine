// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/resources/mesh_asset.hpp>

#include <array>
#include <atomic>
#include <optional>
#include <utility>

#include <assets/bvh.hpp>
#include <assets/mesh_data.hpp>
#include <assets/mesh_distance_field.hpp>
#include <assets/morph_targets.hpp>
#include <assets/skin_bounds.hpp>
#include <rendering_engine/gpu/buffer.hpp>
#include <rendering_engine/gpu/device.hpp>
#include <rendering_engine/lighting/path_tracing_scene.hpp>
#include <rendering_engine/resources/cluster_streaming.hpp>
#include <rendering_engine/wireframe_edges.hpp>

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
        if (morph_offsets.valid())
        {
            m_device->destroy(morph_offsets);
        }
    }

    std::vector<float> pack_morph_offsets(const assets::mesh_data& data)
    {
        std::vector<float> offsets;
        if (!assets::morphable(data))
        {
            return offsets;
        }
        const std::size_t vertex_count = data.vertex_bytes.size() / data.vertex_stride;
        offsets.assign(data.morph_targets.size() * vertex_count * mesh_asset::morph_offset_floats, 0.0f);
        for (std::size_t t = 0; t < data.morph_targets.size(); ++t)
        {
            const assets::morph_target& target = data.morph_targets[t];
            const std::array<const std::vector<core::math::vec3>*, 3> channels{
                &target.positions, &target.normals, &target.tangents};
            for (std::size_t c = 0; c < channels.size(); ++c)
            {
                const std::vector<core::math::vec3>& channel = *channels[c];
                for (std::size_t v = 0; v < channel.size(); ++v)
                {
                    float* out = offsets.data() + (t * vertex_count + v) * mesh_asset::morph_offset_floats + c * 3;
                    out[0] = channel[v].x;
                    out[1] = channel[v].y;
                    out[2] = channel[v].z;
                }
            }
        }
        return offsets;
    }

    core::math::aabb morph_cull_bounds(const std::optional<core::math::aabb>& reach, const core::math::aabb& bounds)
    {
        if (!reach.has_value())
        {
            return bounds;
        }
        return core::math::aabb{bounds.min + reach->min, bounds.max + reach->max};
    }

    namespace
    {
        std::atomic<bool>& trace_geometry_flag() noexcept
        {
            static std::atomic<bool> kept{false};
            return kept;
        }
    } // namespace

    void set_trace_geometry_kept(bool kept) noexcept
    {
        trace_geometry_flag().store(kept, std::memory_order_relaxed);
    }

    bool trace_geometry_kept() noexcept
    {
        return trace_geometry_flag().load(std::memory_order_relaxed);
    }

    void keep_trace_geometry(mesh_asset& mesh, const assets::mesh_data& data, assets::vertex_format format)
    {
        // Rigid, indexed geometry whose records lead with a position, as the
        // hardware scene builds its own from (ray_traceable).
        const bool positioned = format == assets::vertex_format::position ||
                                format == assets::vertex_format::position_uv ||
                                format == assets::vertex_format::position_normal ||
                                format == assets::vertex_format::position_color_normal ||
                                format == assets::vertex_format::position_uv_normal ||
                                format == assets::vertex_format::position_uv_normal_tangent;
        if (!positioned || data.indices.empty() || !data.morph_targets.empty())
        {
            return;
        }
        mesh.trace_triangles =
            std::make_shared<const std::vector<assets::bvh_triangle>>(assets::full_level_triangles(data));
        std::vector<path_tracing_triangle_uvs> uvs = path_tracing_triangle_uvs_of(data, format);
        if (!uvs.empty())
        {
            mesh.trace_uvs = std::make_shared<const std::vector<path_tracing_triangle_uvs>>(std::move(uvs));
        }
    }

    std::shared_ptr<mesh_asset> upload_mesh(gpu::device& device,
                                            const assets::mesh_data& data,
                                            assets::vertex_format format,
                                            std::string key,
                                            const std::shared_ptr<mesh_arena>& arena,
                                            cluster_streaming* streaming)
    {
        if (data.vertex_stride == 0 || data.vertex_bytes.size() < data.vertex_stride)
        {
            return nullptr;
        }

        auto asset = std::make_shared<mesh_asset>(device);
        asset->key = std::move(key);

        asset->vertex_stride = data.vertex_stride;
        asset->format = format;
        asset->lightmap_uvs = data.lightmap_uvs;
        if (!data.indices.empty())
        {
            asset->clusters = data.clusters;
            asset->cluster_hierarchy = data.cluster_hierarchy;
            if (!data.cluster_pages.empty())
            {
                asset->cluster_pages = std::make_shared<const assets::cluster_paging>(data.cluster_pages);
            }
        }
        asset->vertex_count = static_cast<uint32_t>(data.vertex_bytes.size() / data.vertex_stride);
        if (data.distance_field.has_value())
        {
            asset->distance_field = std::make_shared<const assets::mesh_distance_field>(*data.distance_field);
        }
        if (!data.surface_cards.empty())
        {
            asset->surface_cards = std::make_shared<const std::vector<assets::surface_card>>(data.surface_cards);
        }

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

        // Morph targets move the vertices too: the per-joint boxes, which
        // only culling reads, grow by their reach, and the reach is kept for
        // the culling box of a morphed proxy (morph_cull_bounds); the
        // base box stays the shape at rest.
        const bool morphed = assets::morphable(data);
        if (morphed)
        {
            asset->morph_reach = assets::morph_position_extent(data);
            if (const std::optional<core::math::aabb>& extent = asset->morph_reach; extent.has_value())
            {
                for (std::optional<core::math::aabb>& joint : asset->joint_bounds)
                {
                    if (joint.has_value())
                    {
                        joint->min += extent->min;
                        joint->max += extent->max;
                    }
                }
            }
            const std::vector<float> offsets = pack_morph_offsets(data);
            gpu::buffer_descriptor offsets_descriptor{};
            offsets_descriptor.size = offsets.size() * sizeof(float);
            offsets_descriptor.usage = gpu::buffer_usage_storage;
            offsets_descriptor.initial_data = offsets.data();
            asset->morph_offsets = device.create_buffer(offsets_descriptor);
            if (asset->morph_offsets.valid())
            {
                asset->morph_target_count = static_cast<uint32_t>(data.morph_targets.size());
                for (const assets::morph_target& target : data.morph_targets)
                {
                    asset->morph_target_names.push_back(target.name);
                }
            }
        }

        // The path tracer's software hierarchy reads the triangles on the
        // CPU's side, whoever uploads the geometry.
        if (trace_geometry_kept() && !morphed)
        {
            keep_trace_geometry(*asset, data, format);
        }

        // Indexed geometry goes into the arena when there is one: its draw
        // addresses it by base vertex and first index. Morphed geometry keeps
        // buffers of its own, which the morph pass reads as storage.
        if (arena != nullptr && streaming != nullptr && !data.indices.empty() && !morphed &&
            streaming->place(asset, data, arena))
        {
            return asset;
        }
        if (arena != nullptr && !data.indices.empty() && !morphed)
        {
            const std::optional<mesh_arena_allocation> placed =
                arena->place(data.vertex_bytes.data(),
                             data.vertex_bytes.size(),
                             data.vertex_stride,
                             data.indices.data(),
                             data.indices.size(),
                             data.cluster_hierarchy.empty() ? data.clusters : data.cluster_hierarchy);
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
                if (placed->clusters.size != 0)
                {
                    asset->first_cluster = static_cast<uint32_t>(placed->clusters.offset);
                }
                return asset;
            }
        }

        gpu::buffer_descriptor vertex_descriptor{};
        vertex_descriptor.size = data.vertex_bytes.size();
        // Built into the ray-tracing scene's structures too, and read by the
        // compute pass that finds its triangle normals (a device without ray
        // queries ignores the usage).
        const gpu::buffer_usage traced =
            device.features().ray_query ? gpu::buffer_usage_acceleration_structure_input | gpu::buffer_usage_storage
                                        : gpu::buffer_usage_acceleration_structure_input;
        vertex_descriptor.usage =
            (morphed ? gpu::buffer_usage_vertex | gpu::buffer_usage_storage : gpu::buffer_usage_vertex) | traced;
        vertex_descriptor.initial_data = data.vertex_bytes.data();
        asset->vertex_buffer = device.create_buffer(vertex_descriptor);

        if (!data.indices.empty())
        {
            gpu::buffer_descriptor index_descriptor{};
            index_descriptor.size = data.indices.size() * sizeof(uint32_t);
            index_descriptor.usage = gpu::buffer_usage_index | traced;
            // A wireframe's edges are written from the indices in a compute
            // pass on a device that rasterizes no polygon as lines.
            if (draws_wireframe_as_lines(device.features()))
            {
                index_descriptor.usage |= gpu::buffer_usage_storage;
            }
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
