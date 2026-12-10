// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/resources/mesh_arena.hpp>

#include <algorithm>
#include <bit>
#include <cstring>

#include <core/log.hpp>
#include <rendering_engine/gpu/buffer.hpp>
#include <rendering_engine/gpu/device.hpp>

namespace rendering_engine
{
    gpu_cluster pack_cluster(const assets::mesh_cluster& cluster, uint32_t geometry, uint32_t flags) noexcept
    {
        gpu_cluster packed;
        packed.bounds_min = core::math::vec4{cluster.bounds.min, std::bit_cast<float>(cluster.first_index)};
        packed.bounds_max = core::math::vec4{cluster.bounds.max, std::bit_cast<float>(cluster.index_count)};
        packed.cone_apex = core::math::vec4{cluster.cone_apex, cluster.cone_cutoff};
        packed.cone_axis = core::math::vec4{cluster.cone_axis, std::bit_cast<float>(geometry)};
        packed.lod_sphere = core::math::vec4{cluster.lod_center, cluster.lod_radius};
        packed.parent_sphere = core::math::vec4{cluster.parent_center, cluster.parent_radius};
        packed.errors = core::math::vec4{cluster.lod_error, cluster.parent_error, std::bit_cast<float>(flags), 0.0f};
        return packed;
    }

    std::vector<uint32_t> pack_cluster_geometry(std::span<const uint32_t> indices, const assets::mesh_cluster& cluster)
    {
        const uint32_t triangles = cluster.index_count / 3;
        if (static_cast<std::size_t>(cluster.first_index) + cluster.index_count > indices.size() ||
            cluster.index_count % 3 != 0 || triangles > max_cluster_triangles)
        {
            return {};
        }
        std::vector<uint32_t> vertices;
        std::vector<uint32_t> corners;
        corners.reserve(cluster.index_count);
        for (uint32_t i = 0; i < cluster.index_count; ++i)
        {
            const uint32_t vertex = indices[cluster.first_index + i];
            const auto found = std::find(vertices.begin(), vertices.end(), vertex);
            if (found == vertices.end())
            {
                if (vertices.size() == max_cluster_vertices)
                {
                    return {};
                }
                vertices.push_back(vertex);
                corners.push_back(static_cast<uint32_t>(vertices.size() - 1));
            }
            else
            {
                corners.push_back(static_cast<uint32_t>(found - vertices.begin()));
            }
        }
        std::vector<uint32_t> packed;
        packed.reserve(1 + vertices.size() + triangles);
        packed.push_back(static_cast<uint32_t>(vertices.size()));
        packed.insert(packed.end(), vertices.begin(), vertices.end());
        for (uint32_t t = 0; t < triangles; ++t)
        {
            packed.push_back(corners[t * 3] | (corners[t * 3 + 1] << 8) | (corners[t * 3 + 2] << 16));
        }
        return packed;
    }

    mesh_arena::mesh_arena(gpu::device& device) : m_device{&device} {}

    mesh_arena::~mesh_arena()
    {
        for (const word_store* store : {&m_clusters, &m_geometry})
        {
            if (store->buffer.valid())
            {
                m_device->destroy(store->buffer);
            }
        }
        for (page_store& opened : m_pages)
        {
            if (opened.index_buffer.valid())
            {
                m_device->destroy(opened.index_buffer);
            }
            if (opened.vertex_buffer.valid())
            {
                m_device->destroy(opened.vertex_buffer);
            }
        }
    }

    std::optional<mesh_arena_allocation> mesh_arena::place(const void* vertex_data,
                                                           uint64_t vertex_bytes,
                                                           uint32_t vertex_stride,
                                                           const uint32_t* indices,
                                                           uint64_t index_count,
                                                           std::span<const assets::mesh_cluster> clusters)
    {
        const uint64_t index_bytes = index_count * sizeof(uint32_t);
        if (vertex_bytes == 0 || vertex_stride == 0 || index_bytes == 0)
        {
            return std::nullopt;
        }

        // The first page with room for both ranges, else a new one.
        std::optional<mesh_arena_allocation> placed;
        for (std::size_t index = 0; index <= m_pages.size() && !placed.has_value(); ++index)
        {
            if (index == m_pages.size() && !open_page(vertex_bytes + vertex_stride, index_bytes))
            {
                return std::nullopt;
            }
            page_store& candidate = m_pages[index];
            const std::optional<range_allocator::range> vertices =
                candidate.vertices.allocate(vertex_bytes, vertex_stride);
            if (!vertices.has_value())
            {
                continue;
            }
            const std::optional<range_allocator::range> index_range =
                candidate.indices.allocate(index_bytes, sizeof(uint32_t));
            if (!index_range.has_value())
            {
                candidate.vertices.free(*vertices);
                continue;
            }
            placed = mesh_arena_allocation{static_cast<uint32_t>(index), *vertices, *index_range};
        }

        if (!placed.has_value())
        {
            return std::nullopt;
        }
        const page_store& target = m_pages[placed->page];
        m_device->write_buffer(target.vertex_buffer, vertex_data, vertex_bytes, placed->vertices.offset);
        m_device->write_buffer(target.index_buffer, indices, index_bytes, placed->indices.offset);
        place_clusters(*placed, std::span<const uint32_t>{indices, static_cast<std::size_t>(index_count)}, clusters);
        return placed;
    }

    range_allocator::range mesh_arena::reserve_words(word_store& store, uint64_t units)
    {
        if (units == 0)
        {
            return {};
        }
        std::optional<range_allocator::range> placed = store.allocator.allocate(units);
        if (!placed.has_value())
        {
            // A larger buffer, with everything so far at its place.
            const uint64_t capacity = std::max<uint64_t>(
                {uint64_t{4096}, store.allocator.capacity() * 2, store.allocator.capacity() + units});
            gpu::buffer_descriptor descriptor{};
            descriptor.size = static_cast<std::size_t>(capacity * store.unit_words * sizeof(uint32_t));
            descriptor.usage = gpu::buffer_usage_storage | gpu::buffer_usage_copy_dst;
            descriptor.hint = gpu::buffer_usage_hint::static_data;
            std::vector<uint32_t> initial(static_cast<std::size_t>(capacity * store.unit_words), 0u);
            std::copy(store.words.begin(), store.words.end(), initial.begin());
            descriptor.initial_data = initial.data();
            const gpu::buffer grown = m_device->create_buffer(descriptor);
            if (!grown.valid())
            {
                LOG_WRN("mesh arena: could not grow the %s to %llu units; placing a mesh without them",
                        store.label,
                        static_cast<unsigned long long>(capacity));
                return {};
            }
            m_device->set_debug_name(grown, store.label);
            if (store.buffer.valid())
            {
                m_device->destroy(store.buffer);
            }
            store.buffer = grown;
            store.words = std::move(initial);
            store.allocator.grow(capacity);
            placed = store.allocator.allocate(units);
            if (!placed.has_value())
            {
                return {};
            }
        }
        return *placed;
    }

    void mesh_arena::write_words(word_store& store, range_allocator::range range, std::span<const uint32_t> words)
    {
        if (words.empty())
        {
            return;
        }
        const auto first = static_cast<std::size_t>(range.offset * store.unit_words);
        std::copy(words.begin(), words.end(), store.words.begin() + static_cast<std::ptrdiff_t>(first));
        m_device->write_buffer(store.buffer, words.data(), words.size_bytes(), first * sizeof(uint32_t));
    }

    range_allocator::range mesh_arena::place_words(word_store& store, std::span<const uint32_t> words)
    {
        const range_allocator::range placed = reserve_words(store, words.size() / store.unit_words);
        if (placed.size != 0)
        {
            write_words(store, placed, words);
        }
        return placed;
    }

    void mesh_arena::place_clusters(mesh_arena_allocation& placed,
                                    std::span<const uint32_t> indices,
                                    std::span<const assets::mesh_cluster> clusters)
    {
        if (clusters.empty())
        {
            return;
        }
        // Every cluster's geometry, back to back, or none when one cluster
        // does not suit a mesh shader.
        std::vector<uint32_t> geometry;
        std::vector<uint32_t> offsets;
        offsets.reserve(clusters.size());
        for (const assets::mesh_cluster& cluster : clusters)
        {
            const std::vector<uint32_t> packed = pack_cluster_geometry(indices, cluster);
            if (packed.empty())
            {
                geometry.clear();
                offsets.clear();
                break;
            }
            offsets.push_back(static_cast<uint32_t>(geometry.size()));
            geometry.insert(geometry.end(), packed.begin(), packed.end());
        }
        uint32_t geometry_base = no_cluster_geometry;
        if (!geometry.empty())
        {
            placed.cluster_geometry = place_words(m_geometry, geometry);
            if (placed.cluster_geometry.size != 0)
            {
                geometry_base = static_cast<uint32_t>(placed.cluster_geometry.offset);
            }
        }

        std::vector<uint32_t> records(clusters.size() * m_clusters.unit_words);
        for (std::size_t i = 0; i < clusters.size(); ++i)
        {
            const uint32_t offset =
                geometry_base == no_cluster_geometry ? no_cluster_geometry : geometry_base + offsets[i];
            const gpu_cluster packed = pack_cluster(clusters[i], offset);
            std::memcpy(&records[i * m_clusters.unit_words], &packed, sizeof(packed));
        }
        placed.clusters = place_words(m_clusters, records);
        {
            // diag: what the mesh stage will read of this mesh.
            uint32_t most_vertices = 0;
            uint32_t most_triangles = 0;
            for (std::size_t i = 0; i < offsets.size(); ++i)
            {
                most_vertices = std::max(most_vertices, geometry[offsets[i]]);
                most_triangles = std::max(most_triangles, clusters[i].index_count / 3);
            }
            LOG_WRN("diag: mesh arena: page %u, %zu clusters at record %llu (%llu records held), geometry %u "
                    "(%zu words, %llu words held), at most %u vertices and %u triangles a cluster, %llu indices",
                    placed.page,
                    clusters.size(),
                    static_cast<unsigned long long>(placed.clusters.offset),
                    static_cast<unsigned long long>(m_clusters.allocator.capacity()),
                    geometry_base,
                    geometry.size(),
                    static_cast<unsigned long long>(m_geometry.allocator.capacity()),
                    most_vertices,
                    most_triangles,
                    static_cast<unsigned long long>(indices.size()));
        }
        if (placed.clusters.size == 0 && placed.cluster_geometry.size != 0)
        {
            m_geometry.allocator.free(placed.cluster_geometry);
            placed.cluster_geometry = {};
        }
    }

    bool mesh_arena::patch_cluster(const mesh_arena_allocation& allocation,
                                   uint32_t cluster,
                                   cluster_word word,
                                   uint32_t value)
    {
        if (cluster >= allocation.clusters.size)
        {
            return false;
        }
        const auto at = static_cast<std::size_t>((allocation.clusters.offset + cluster) * m_clusters.unit_words +
                                                 static_cast<uint32_t>(word));
        if (at >= m_clusters.words.size())
        {
            return false;
        }
        m_clusters.words[at] = value;
        m_patched_first = std::min(m_patched_first, at);
        m_patched_end = std::max(m_patched_end, at + 1);
        return true;
    }

    uint32_t
    mesh_arena::cluster_word_of(const mesh_arena_allocation& allocation, uint32_t cluster, cluster_word word) const
    {
        const auto at = static_cast<std::size_t>((allocation.clusters.offset + cluster) * m_clusters.unit_words +
                                                 static_cast<uint32_t>(word));
        return cluster < allocation.clusters.size && at < m_clusters.words.size() ? m_clusters.words[at] : 0u;
    }

    void mesh_arena::flush_cluster_patches()
    {
        if (m_patched_first < m_patched_end && m_clusters.buffer.valid())
        {
            m_device->write_buffer(m_clusters.buffer,
                                   m_clusters.words.data() + m_patched_first,
                                   (m_patched_end - m_patched_first) * sizeof(uint32_t),
                                   m_patched_first * sizeof(uint32_t));
        }
        m_patched_first = SIZE_MAX;
        m_patched_end = 0;
    }

    std::optional<mesh_arena_allocation>
    mesh_arena::place_cluster_records(uint32_t page, std::span<const assets::mesh_cluster> clusters, uint32_t flags)
    {
        if (page >= m_pages.size() || clusters.empty())
        {
            return std::nullopt;
        }
        std::vector<uint32_t> records(clusters.size() * m_clusters.unit_words);
        for (std::size_t i = 0; i < clusters.size(); ++i)
        {
            assets::mesh_cluster unplaced = clusters[i];
            unplaced.first_index = 0;
            const gpu_cluster packed = pack_cluster(unplaced, no_cluster_geometry, flags);
            std::memcpy(&records[i * m_clusters.unit_words], &packed, sizeof(packed));
        }
        mesh_arena_allocation placed{.page = page};
        placed.clusters = place_words(m_clusters, records);
        if (placed.clusters.size == 0)
        {
            return std::nullopt;
        }
        return placed;
    }

    std::optional<cluster_page_placement> mesh_arena::reserve_cluster_page(std::optional<uint32_t> page,
                                                                           uint64_t vertex_bytes,
                                                                           uint32_t vertex_stride,
                                                                           uint64_t index_count,
                                                                           uint64_t geometry_words)
    {
        const uint64_t index_bytes = index_count * sizeof(uint32_t);
        if (vertex_bytes == 0 || vertex_stride == 0 || index_bytes == 0 || geometry_words == 0)
        {
            return std::nullopt;
        }
        std::optional<cluster_page_placement> placed;
        const std::size_t first = page.has_value() ? *page : 0;
        const std::size_t last = page.has_value() ? *page + 1 : m_pages.size() + 1;
        for (std::size_t index = first; index < last && !placed.has_value(); ++index)
        {
            if (index == m_pages.size())
            {
                if (page.has_value() || !open_page(vertex_bytes + vertex_stride, index_bytes))
                {
                    return std::nullopt;
                }
            }
            page_store& candidate = m_pages[index];
            const std::optional<range_allocator::range> vertices =
                candidate.vertices.allocate(vertex_bytes, vertex_stride);
            if (!vertices.has_value())
            {
                continue;
            }
            const std::optional<range_allocator::range> index_range =
                candidate.indices.allocate(index_bytes, sizeof(uint32_t));
            if (!index_range.has_value())
            {
                candidate.vertices.free(*vertices);
                continue;
            }
            placed = cluster_page_placement{static_cast<uint32_t>(index), *vertices, *index_range};
        }
        if (!placed.has_value())
        {
            return std::nullopt;
        }
        placed->geometry = reserve_words(m_geometry, geometry_words);
        if (placed->geometry.size == 0)
        {
            m_pages[placed->page].vertices.free(placed->vertices);
            m_pages[placed->page].indices.free(placed->indices);
            return std::nullopt;
        }
        return placed;
    }

    void mesh_arena::write_cluster_page(const cluster_page_placement& placement,
                                        const void* vertices,
                                        std::span<const uint32_t> indices,
                                        std::span<const uint32_t> geometry_words)
    {
        const page_store& target = m_pages[placement.page];
        m_device->write_buffer(target.vertex_buffer, vertices, placement.vertices.size, placement.vertices.offset);
        m_device->write_buffer(target.index_buffer, indices.data(), indices.size_bytes(), placement.indices.offset);
        write_words(m_geometry, placement.geometry, geometry_words);
    }

    void mesh_arena::free_cluster_page(const cluster_page_placement& placement)
    {
        page_store& owner = m_pages[placement.page];
        owner.vertices.free(placement.vertices);
        owner.indices.free(placement.indices);
        m_geometry.allocator.free(placement.geometry);
    }

    void mesh_arena::free(const mesh_arena_allocation& allocation)
    {
        page_store& owner = m_pages[allocation.page];
        if (allocation.vertices.size != 0)
        {
            owner.vertices.free(allocation.vertices);
        }
        if (allocation.indices.size != 0)
        {
            owner.indices.free(allocation.indices);
        }
        if (allocation.clusters.size != 0)
        {
            m_clusters.allocator.free(allocation.clusters);
        }
        if (allocation.cluster_geometry.size != 0)
        {
            m_geometry.allocator.free(allocation.cluster_geometry);
        }
    }

    uint64_t mesh_arena::used_bytes() const noexcept
    {
        uint64_t used = 0;
        for (const page_store& opened : m_pages)
        {
            used += opened.vertices.used() + opened.indices.used();
        }
        return used;
    }

    bool mesh_arena::open_page(uint64_t vertex_bytes, uint64_t index_bytes)
    {
        // A mesh larger than a page gets a page of its own size (the caller
        // adds the room the alignment to its stride can take).
        page_store opened{};
        const uint64_t vertex_capacity = std::max(page_vertex_bytes, vertex_bytes);
        const uint64_t index_capacity = std::max(page_index_bytes, index_bytes);

        // The geometry is also what the ray-tracing scene's structures are
        // built from, and what its triangle normals are computed from in a
        // compute pass; a device without ray queries ignores the usage.
        const gpu::buffer_usage traced =
            m_device->features().ray_query ? gpu::buffer_usage_acceleration_structure_input | gpu::buffer_usage_storage
                                           : gpu::buffer_usage_acceleration_structure_input;
        gpu::buffer_descriptor vertex_descriptor{};
        vertex_descriptor.size = static_cast<size_t>(vertex_capacity);
        vertex_descriptor.usage = gpu::buffer_usage_vertex | gpu::buffer_usage_copy_dst | traced;
        // A mesh shader reads the vertices as storage.
        if (m_device->features().mesh_shader)
        {
            vertex_descriptor.usage |= gpu::buffer_usage_storage;
        }
        vertex_descriptor.hint = gpu::buffer_usage_hint::static_data;
        opened.vertex_buffer = m_device->create_buffer(vertex_descriptor);

        gpu::buffer_descriptor index_descriptor{};
        index_descriptor.size = static_cast<size_t>(index_capacity);
        index_descriptor.usage = gpu::buffer_usage_index | gpu::buffer_usage_copy_dst | traced;
        index_descriptor.hint = gpu::buffer_usage_hint::static_data;
        opened.index_buffer = m_device->create_buffer(index_descriptor);

        if (!opened.vertex_buffer.valid() || !opened.index_buffer.valid())
        {
            LOG_ERR("mesh arena: could not create a page of %llu vertex and %llu index bytes",
                    static_cast<unsigned long long>(vertex_capacity),
                    static_cast<unsigned long long>(index_capacity));
            if (opened.vertex_buffer.valid())
            {
                m_device->destroy(opened.vertex_buffer);
            }
            if (opened.index_buffer.valid())
            {
                m_device->destroy(opened.index_buffer);
            }
            return false;
        }
        m_device->set_debug_name(opened.vertex_buffer, "mesh arena vertices");
        m_device->set_debug_name(opened.index_buffer, "mesh arena indices");
        opened.vertices = range_allocator(vertex_capacity);
        opened.indices = range_allocator(index_capacity);
        m_pages.push_back(std::move(opened));
        LOG_DBG("mesh arena: page %zu opened (%llu vertex, %llu index bytes)",
                m_pages.size() - 1,
                static_cast<unsigned long long>(vertex_capacity),
                static_cast<unsigned long long>(index_capacity));
        return true;
    }
} // namespace rendering_engine
