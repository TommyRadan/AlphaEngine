// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file mesh_arena.hpp
 * @brief Shared vertex and index buffers that many meshes' geometry is
 *        suballocated from, so many meshes draw from one binding.
 */

#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <vector>

#include <assets/mesh_data.hpp>

#include <core/export.hpp>
#include <core/math/vec4.hpp>
#include <rendering_engine/gpu/handle.hpp>
#include <rendering_engine/resources/range_allocator.hpp>

namespace rendering_engine
{
    namespace gpu
    {
        struct device;
    }

    /**
     * @brief One cluster of a mesh's full level as the GPU culling reads it,
     *        in the std430 layout of @c CullCluster (include/gpu_cull.hlsli):
     *        its object-space box, with the first of its indices (relative
     *        to the mesh's first index) in the minimum's w and its index
     *        count in the maximum's w, as the bits of a uint; and its
     *        backface cone, the apex with the cutoff in w and the axis.
     */
    struct gpu_cluster
    {
        core::math::vec4 bounds_min{};
        core::math::vec4 bounds_max{};
        core::math::vec4 cone_apex{};
        core::math::vec4 cone_axis{};
    };

    static_assert(sizeof(gpu_cluster) == 64, "a cluster is four vec4s");

    /** @brief @p cluster as @ref gpu_cluster holds it. */
    ALPHA_API gpu_cluster pack_cluster(const assets::mesh_cluster& cluster) noexcept;

    /**
     * @brief Where one mesh's geometry lives in a @ref mesh_arena: the page,
     *        and its vertex and index ranges in that page's buffers.
     */
    struct mesh_arena_allocation
    {
        uint32_t page{0};
        range_allocator::range vertices{};
        range_allocator::range indices{};
        // The mesh's clusters in the arena's cluster buffer, in clusters;
        // empty for a mesh without them.
        range_allocator::range clusters{};
    };

    /**
     * @brief Pages of one vertex buffer and one index buffer each, from which
     *        meshes take aligned ranges.
     *
     * A mesh's vertices land at a multiple of its vertex stride, so its first
     * vertex is a whole base vertex in units of that stride, and its 32-bit
     * indices at a whole first index, both of which a draw takes as its
     * offsets; the indices stay relative to the mesh's own first vertex.
     * Every mesh of one page draws from the same two buffers, whatever its
     * vertex format, so a run of draws over them binds them once. A mesh
     * goes into the first page with room for both its ranges; when none
     * has, a new page is opened, sized to the mesh when the mesh is larger
     * than @ref page_vertex_bytes or @ref page_index_bytes. Pages stay open
     * once made, so a range a mesh frees is reused by the next that fits.
     *
     * The arena also keeps every placed mesh's clusters
     * (@c assets::mesh_data::clusters) in one storage buffer, which the GPU
     * culling reads them from by a mesh's first cluster: it grows, keeping
     * every mesh's place, when a mesh's clusters do not fit, so its handle
     * changes then (@ref cluster_buffer).
     *
     * Owned through a @c std::shared_ptr by the asset cache and by every mesh
     * placed in it, so the buffers outlive the last mesh that draws from
     * them; the buffers are released on the device the arena was made with,
     * which must outlive the arena. Main-thread only, like the device's
     * uploads.
     */
    class ALPHA_API mesh_arena
    {
    public:
        /** @brief Vertex bytes of an ordinary page. */
        static constexpr uint64_t page_vertex_bytes = 32ull << 20;

        /** @brief Index bytes of an ordinary page. */
        static constexpr uint64_t page_index_bytes = 16ull << 20;

        explicit mesh_arena(gpu::device& device);
        ~mesh_arena();

        mesh_arena(const mesh_arena&) = delete;
        mesh_arena& operator=(const mesh_arena&) = delete;
        mesh_arena(mesh_arena&&) = delete;
        mesh_arena& operator=(mesh_arena&&) = delete;

        /**
         * @brief Places @p vertex_bytes of vertices of @p vertex_stride bytes
         *        and @p indices 32-bit indices, writing both through the
         *        device, and @p clusters in the cluster buffer, or nothing
         *        when a page cannot be created. A mesh whose clusters the
         *        cluster buffer cannot take is placed without them.
         */
        std::optional<mesh_arena_allocation> place(const void* vertex_data,
                                                   uint64_t vertex_bytes,
                                                   uint32_t vertex_stride,
                                                   const uint32_t* indices,
                                                   uint64_t index_count,
                                                   std::span<const assets::mesh_cluster> clusters = {});

        /** @brief Returns @p allocation's ranges to their page. */
        void free(const mesh_arena_allocation& allocation);

        /** @brief The vertex buffer of page @p page. */
        gpu::buffer vertex_buffer(uint32_t page) const noexcept
        {
            return m_pages[page].vertex_buffer;
        }

        /** @brief The index buffer of page @p page. */
        gpu::buffer index_buffer(uint32_t page) const noexcept
        {
            return m_pages[page].index_buffer;
        }

        /**
         * @brief The storage buffer of every placed mesh's clusters
         *        (@ref gpu_cluster records), or an invalid handle before any
         *        mesh with clusters was placed.
         */
        gpu::buffer cluster_buffer() const noexcept
        {
            return m_cluster_buffer;
        }

        /** @brief Number of pages opened. */
        std::size_t page_count() const noexcept
        {
            return m_pages.size();
        }

        /** @brief Bytes in use across every page's vertex and index buffers. */
        uint64_t used_bytes() const noexcept;

    private:
        struct page
        {
            gpu::buffer vertex_buffer{};
            gpu::buffer index_buffer{};
            range_allocator vertices;
            range_allocator indices;
        };

        // Opens a page of at least the given sizes; false when the device
        // cannot create its buffers.
        bool open_page(uint64_t vertex_bytes, uint64_t index_bytes);

        // Places @p clusters in the cluster buffer, growing it when they do
        // not fit; empty when it cannot.
        range_allocator::range place_clusters(std::span<const assets::mesh_cluster> clusters);

        gpu::device* m_device;
        std::vector<page> m_pages;
        // The cluster buffer, its allocator (in clusters) and the records it
        // holds, kept on the CPU so a grown buffer starts with them.
        gpu::buffer m_cluster_buffer{};
        range_allocator m_clusters;
        std::vector<gpu_cluster> m_cluster_records;
    };
} // namespace rendering_engine
