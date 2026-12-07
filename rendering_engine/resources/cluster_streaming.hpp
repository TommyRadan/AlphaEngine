// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file cluster_streaming.hpp
 * @brief Virtualized geometry's streamed meshes on the GPU: a mesh whose
 *        cluster hierarchy is cut into pages (@c assets::mesh_data::cluster_pages)
 *        holds in the mesh arena only the pages a view needs, within the
 *        @c streaming section's @c cluster_budget_mb.
 *
 * A streamed mesh's arena allocation holds its cluster records alone, each
 * absent until its page is resident; its root page is placed with it, the
 * coarsest surface, which a draw of the whole mesh draws. Each page that
 * arrives (@ref cluster_page_streamer) takes vertices, indices and cluster
 * geometry in the same arena page, its vertex indices counted from vertex 0
 * of the page's buffer, and its clusters' records are patched to name their
 * index runs and geometry and to read as held; the clusters standing for
 * its groups stop standing in for them (@c cluster_source_absent). An
 * evicted page is patched back before its ranges go. So every pass that
 * draws clusters from their records — the mesh shader, the indirect path and
 * the shadow casters — draws what is held, and the cut rule keeps the
 * surface closed whatever that is (@c cluster_cut_selected).
 *
 * Which pages a frame needs comes from the view on the CPU
 * (@ref collect_cluster_page_demand), through the same cut rule the GPU
 * selection runs: the pages whose clusters it draws, and the finer pages of
 * the clusters it draws in their place.
 *
 * A path that draws a streamed mesh whole (an instanced draw, a skinned
 * one, a mesh particle, or any draw while cluster culling is off) asks for
 * it whole (@c mesh_asset::ask_whole): its next update reads every page and
 * holds the mesh whole, its full level first, so that path draws the full
 * level and the mesh streams no more. Until then it draws the root page,
 * and so do the ray-tracing structures built over a streamed mesh (its
 * vertex count runs to the root page's last vertex from vertex 0).
 * Geometry with lightmap UVs (the bake and the lightmap lookup address its
 * vertices) or morph targets does not stream, and keeps its whole hierarchy
 * in the arena, as does every mesh while cluster streaming is off;
 * @ref refusal says why, which the cache logs once at debug level.
 */

#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <string_view>
#include <vector>

#include <assets/mesh_data.hpp>
#include <core/export.hpp>
#include <rendering_engine/passes/cluster_lod.hpp>
#include <rendering_engine/resources/cluster_page_streamer.hpp>
#include <rendering_engine/resources/mesh_arena.hpp>

namespace core
{
    class async_io;
}

namespace rendering_engine
{
    namespace gpu
    {
        struct device;
    }
    struct mesh_asset;
    struct render_world;

    /** @brief See the file comment. */
    class ALPHA_API cluster_streaming
    {
    public:
        cluster_streaming() = default;
        cluster_streaming(const cluster_streaming&) = delete;
        cluster_streaming& operator=(const cluster_streaming&) = delete;
        ~cluster_streaming();

        /**
         * @brief Starts streaming within @p budget_bytes on @p device, reading
         *        on @p io, at most @p max_loading pages at once; @p enabled
         *        false streams nothing.
         */
        void init(gpu::device& device,
                  core::async_io* io,
                  bool enabled,
                  std::uint64_t budget_bytes,
                  std::uint32_t max_loading);

        /** @brief Releases every streamed mesh's pages and stops. */
        void quit();

        /** @brief Whether meshes stream. */
        bool enabled() const noexcept
        {
            return m_device != nullptr && m_enabled;
        }

        /** @brief Sets the budget, which the next @ref update keeps. */
        void set_budget(std::uint64_t budget_bytes) noexcept
        {
            m_streamer.set_budget(budget_bytes);
        }

        /**
         * @brief Why @p data does not stream here, or empty when it does:
         *        streaming is off, it has no pages, its root page's payload is
         *        not in memory, or it has lightmap UVs or morph targets.
         */
        std::string_view refusal(const assets::mesh_data& data) const;

        /**
         * @brief Places @p data as a streamed mesh of @p asset in @p arena:
         *        its cluster records and its root page, which @p asset then
         *        draws whole (its buffers, base vertex 0, first index and
         *        index count). False, placing nothing, when it cannot
         *        (@ref refusal, or the arena has no room), for the caller to
         *        place it whole.
         */
        bool place(const std::shared_ptr<mesh_asset>& asset,
                   const assets::mesh_data& data,
                   const std::shared_ptr<mesh_arena>& arena);

        /**
         * @brief Asks for @p page of the streamed mesh @p asset this frame;
         *        nothing for a mesh that does not stream.
         */
        void request(const mesh_asset& asset, std::uint32_t page, float priority);

        /**
         * @brief One frame: forgets the meshes whose assets are gone, carries
         *        out the residency's plan (uploads, evictions, reads) and
         *        writes the patched cluster records.
         */
        void update();

        /** @brief What the streamer did in the latest @ref update. */
        const cluster_streaming_stats& stats() const noexcept
        {
            return m_streamer.stats();
        }

        /**
         * @brief Holds the streamed mesh @p asset whole: reads every page
         *        (from its cooked model, or memory), places them in one run of
         *        its arena page with the full level's indices first, patches
         *        every record to held and stops streaming it. False, leaving
         *        it streaming, when a page cannot be read or placed.
         */
        bool hold_whole(const mesh_asset& asset);

        /** @brief Whether @p asset is held whole after streaming. */
        bool held_whole(const mesh_asset& asset) const;

        /** @brief Streamed meshes held. */
        std::size_t mesh_count() const noexcept;

        /**
         * @brief The residency flags @p asset's cluster @p cluster carries
         *        (@c cluster_absent, @c cluster_source_absent), as the GPU
         *        reads them; 0 for a mesh that does not stream.
         */
        std::uint32_t cluster_flags(const mesh_asset& asset, std::uint32_t cluster) const;

        /** @brief The pages of the streamed mesh @p asset, or null for a mesh that does not stream. */
        const assets::cluster_paging* paging_of(const mesh_asset& asset) const;

    private:
        struct mesh_entry
        {
            std::weak_ptr<mesh_asset> asset;
            // The asset's own pointer, to find the entry from it while it lives.
            const mesh_asset* key{nullptr};
            std::shared_ptr<const assets::cluster_paging> paging;
            std::shared_ptr<mesh_arena> arena;
            mesh_arena_allocation records;
            std::vector<assets::mesh_cluster> clusters;
            std::uint32_t vertex_stride{0};
            std::uint32_t first_index{0};
            // Per group, the clusters simplified from it.
            std::vector<std::vector<std::uint32_t>> sourced_by;
            std::vector<std::optional<cluster_page_placement>> placements;
            // Where the whole mesh lives once held whole (@ref hold_whole).
            std::optional<cluster_page_placement> whole;
            bool live{false};
            // The asset is gone: releasing a page frees its ranges only.
            bool expired{false};
        };

        // Places @p payload of page @p page of @p entry in its arena page
        // and patches its clusters' records; the geometry words' base, or
        // nothing when it does not fit.
        std::optional<std::uint32_t> upload(mesh_entry& entry, std::uint32_t page, std::span<const std::byte> payload);
        // Patches page @p page's clusters back to absent and frees its ranges.
        void release(mesh_entry& entry, std::uint32_t page);
        mesh_entry* find(const mesh_asset& asset);
        const mesh_entry* find(const mesh_asset& asset) const;

        gpu::device* m_device{nullptr};
        bool m_enabled{false};
        cluster_page_streamer m_streamer;
        // By the streamer's mesh id.
        std::vector<mesh_entry> m_meshes;
    };

    /**
     * @brief Asks @p streaming for the pages the active camera of @p world
     *        needs this frame, at @p threshold pixels of error on a viewport
     *        @p viewport_height pixels high: for every visible streamed mesh
     *        proxy in the camera's frustum, each resident page holding a
     *        cluster the cut rule draws, and the page of each finer group a
     *        drawn cluster stands in for whose own error is over the
     *        threshold, wanted by how many pixels that error covers.
     */
    ALPHA_API void collect_cluster_page_demand(const render_world& world,
                                               float viewport_height,
                                               float threshold,
                                               cluster_streaming& streaming);

    /**
     * @brief The same for one mesh drawn by @p world_matrix at @p world_scale
     *        under @p view, for a caller that places its own draws.
     */
    ALPHA_API void request_cluster_pages(cluster_streaming& streaming,
                                         const mesh_asset& asset,
                                         const cluster_lod_view& view,
                                         const core::math::mat4& world_matrix,
                                         float world_scale);
} // namespace rendering_engine
