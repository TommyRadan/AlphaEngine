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
     * @brief One cluster of a mesh as the GPU culling reads it,
     *        in the std430 layout of @c CullCluster (include/gpu_cull.hlsli):
     *        its object-space box, with the first of its indices (relative
     *        to the mesh's first index) in the minimum's w and its index
     *        count in the maximum's w, as the bits of a uint; its backface
     *        cone, the apex with the cutoff in w and the axis; and in the
     *        axis's w, as the bits of a uint, where its geometry starts in
     *        the arena's cluster geometry buffer (@ref pack_cluster_geometry),
     *        or @ref no_cluster_geometry; then the sphere its level-of-detail
     *        error is measured in and its parent's (the centre, the radius in
     *        w), and the two errors (@c assets::mesh_cluster::lod_error and
     *        @c parent_error in x and y), with the cluster's residency flags
     *        in z as the bits of a uint (@ref cluster_absent,
     *        @ref cluster_source_absent; 0 for a mesh whose clusters are all
     *        held).
     */
    struct gpu_cluster
    {
        core::math::vec4 bounds_min{};
        core::math::vec4 bounds_max{};
        core::math::vec4 cone_apex{};
        core::math::vec4 cone_axis{};
        core::math::vec4 lod_sphere{};
        core::math::vec4 parent_sphere{};
        core::math::vec4 errors{};
    };

    static_assert(sizeof(gpu_cluster) == 112, "a cluster is seven vec4s");

    /**
     * @brief A residency flag of @ref gpu_cluster: the cluster's group is not
     *        held (its page is not resident), so the culling never selects it.
     */
    inline constexpr uint32_t cluster_absent = 1u;

    /**
     * @brief A residency flag of @ref gpu_cluster: the finer group the
     *        cluster was simplified from is not held, so the culling draws the
     *        cluster in that group's place whatever its own error.
     */
    inline constexpr uint32_t cluster_source_absent = 2u;

    /** @brief The words of a @ref gpu_cluster record @ref mesh_arena::patch_cluster changes. */
    enum class cluster_word : uint32_t
    {
        // The first of its indices, relative to the mesh's first index.
        first_index = 3,
        // Where its geometry starts in the cluster geometry buffer.
        geometry = 15,
        // Its residency flags.
        flags = 26,
    };

    /** @brief The geometry offset of a cluster without geometry for mesh shaders. */
    inline constexpr uint32_t no_cluster_geometry = 0xffffffffu;

    /** @brief The most vertices a cluster drawn by a mesh shader may use. */
    inline constexpr uint32_t max_cluster_vertices = 64;

    /** @brief The most triangles a cluster drawn by a mesh shader may have. */
    inline constexpr uint32_t max_cluster_triangles = 124;

    /**
     * @brief @p cluster as @ref gpu_cluster holds it, its geometry at word
     *        @p geometry of the cluster geometry buffer.
     */
    ALPHA_API gpu_cluster pack_cluster(const assets::mesh_cluster& cluster,
                                       uint32_t geometry = no_cluster_geometry,
                                       uint32_t flags = 0) noexcept;

    /**
     * @brief The geometry a mesh shader draws @p cluster of the geometry
     *        whose indices are @p indices from: a word holding the number of
     *        vertices the cluster uses, then each of them (an index into the
     *        geometry's vertices, as its indices give it), in the order its
     *        triangles first use them, then its triangles, a word each, the
     *        three corners as positions in that list in its low three bytes.
     *        Empty when the cluster's run lies outside @p indices, or uses
     *        more than @ref max_cluster_vertices vertices or has more than
     *        @ref max_cluster_triangles triangles.
     */
    ALPHA_API std::vector<uint32_t> pack_cluster_geometry(std::span<const uint32_t> indices,
                                                          const assets::mesh_cluster& cluster);

    /**
     * @brief Where one mesh's geometry lives in a @ref mesh_arena: the page,
     *        and its vertex and index ranges in that page's buffers.
     */
    struct mesh_arena_allocation
    {
        uint32_t page{0};
        range_allocator::range vertices{};
        range_allocator::range indices{};
        // The mesh's clusters in the arena's cluster buffer, in clusters,
        // and their geometry in its cluster geometry buffer, in words;
        // empty for a mesh without them, the geometry also for a mesh with a
        // cluster too large for a mesh shader.
        range_allocator::range clusters{};
        range_allocator::range cluster_geometry{};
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
     * culling reads them from by a mesh's first cluster, and what a mesh
     * shader draws each of them from (@ref pack_cluster_geometry) in
     * another: each grows, keeping every mesh's place, when a mesh's do not
     * fit, so its handle changes then (@ref cluster_buffer,
     * @ref cluster_geometry_buffer). On a device with mesh shaders the pages'
     * vertex buffers are storage buffers too, which a mesh shader reads the
     * vertices from.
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

        /**
         * @brief Sets word @p word of the record of cluster @p cluster (of
         *        @p allocation's clusters) to @p value, on the CPU at once
         *        and on the GPU at the next @ref flush_cluster_patches; false
         *        when the allocation has no such cluster.
         */
        bool
        patch_cluster(const mesh_arena_allocation& allocation, uint32_t cluster, cluster_word word, uint32_t value);

        /** @brief A word of a placed cluster record, as the CPU holds it (0 past the records). */
        uint32_t cluster_word_of(const mesh_arena_allocation& allocation, uint32_t cluster, cluster_word word) const;

        /**
         * @brief Writes the cluster records @ref patch_cluster changed since
         *        the last flush, as one write of the span they cover.
         */
        void flush_cluster_patches();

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
            return m_clusters.buffer;
        }

        /**
         * @brief The storage buffer of every placed cluster's geometry
         *        (@ref pack_cluster_geometry, 32-bit words), or an invalid
         *        handle before any was placed.
         */
        gpu::buffer cluster_geometry_buffer() const noexcept
        {
            return m_geometry.buffer;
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

        // A storage buffer of 32-bit words, allocated in units of
        // unit_words words, its allocator (in units) and its words, kept on
        // the CPU so a grown buffer starts with them.
        struct word_store
        {
            const char* label{nullptr};
            uint32_t unit_words{1};
            gpu::buffer buffer{};
            range_allocator allocator;
            std::vector<uint32_t> words;
        };

        // Places @p words (whole units) in @p store, growing it when they
        // do not fit; empty when it cannot.
        range_allocator::range place_words(word_store& store, std::span<const uint32_t> words);

        // Places @p clusters, and their geometry when every one has any.
        void place_clusters(mesh_arena_allocation& placed,
                            std::span<const uint32_t> indices,
                            std::span<const assets::mesh_cluster> clusters);

        gpu::device* m_device;
        std::vector<page> m_pages;
        // The words of the cluster buffer patched since the last flush.
        std::size_t m_patched_first{SIZE_MAX};
        std::size_t m_patched_end{0};
        word_store m_clusters{"mesh arena clusters", sizeof(gpu_cluster) / sizeof(uint32_t)};
        word_store m_geometry{"mesh arena cluster geometry", 1};
    };
} // namespace rendering_engine
