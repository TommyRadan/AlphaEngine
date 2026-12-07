// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/resources/mesh_arena.hpp>

#include <algorithm>

#include <core/log.hpp>
#include <rendering_engine/gpu/buffer.hpp>
#include <rendering_engine/gpu/device.hpp>

namespace rendering_engine
{
    mesh_arena::mesh_arena(gpu::device& device) : m_device{&device} {}

    mesh_arena::~mesh_arena()
    {
        for (page& opened : m_pages)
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
                                                           uint64_t index_count)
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
            page& candidate = m_pages[index];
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
        const page& target = m_pages[placed->page];
        m_device->write_buffer(target.vertex_buffer, vertex_data, vertex_bytes, placed->vertices.offset);
        m_device->write_buffer(target.index_buffer, indices, index_bytes, placed->indices.offset);
        return placed;
    }

    void mesh_arena::free(const mesh_arena_allocation& allocation)
    {
        page& owner = m_pages[allocation.page];
        owner.vertices.free(allocation.vertices);
        owner.indices.free(allocation.indices);
    }

    uint64_t mesh_arena::used_bytes() const noexcept
    {
        uint64_t used = 0;
        for (const page& opened : m_pages)
        {
            used += opened.vertices.used() + opened.indices.used();
        }
        return used;
    }

    bool mesh_arena::open_page(uint64_t vertex_bytes, uint64_t index_bytes)
    {
        // A mesh larger than a page gets a page of its own size (the caller
        // adds the room the alignment to its stride can take).
        page opened{};
        const uint64_t vertex_capacity = std::max(page_vertex_bytes, vertex_bytes);
        const uint64_t index_capacity = std::max(page_index_bytes, index_bytes);

        gpu::buffer_descriptor vertex_descriptor{};
        vertex_descriptor.size = static_cast<size_t>(vertex_capacity);
        // The geometry is also what the ray-tracing scene's structures are
        // built from; a device without ray queries ignores the usage.
        vertex_descriptor.usage =
            gpu::buffer_usage_vertex | gpu::buffer_usage_copy_dst | gpu::buffer_usage_acceleration_structure_input;
        vertex_descriptor.hint = gpu::buffer_usage_hint::static_data;
        opened.vertex_buffer = m_device->create_buffer(vertex_descriptor);

        gpu::buffer_descriptor index_descriptor{};
        index_descriptor.size = static_cast<size_t>(index_capacity);
        index_descriptor.usage =
            gpu::buffer_usage_index | gpu::buffer_usage_copy_dst | gpu::buffer_usage_acceleration_structure_input;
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
