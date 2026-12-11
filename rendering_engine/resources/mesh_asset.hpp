// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file mesh_asset.hpp
 * @brief Shared GPU geometry: a vertex (and optional index) buffer pair owned
 *        through a reference-counted asset handle.
 */

#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <assets/mesh_data.hpp>
#include <assets/vertex.hpp>
#include <core/export.hpp>
#include <core/math/aabb.hpp>
#include <core/math/vec2.hpp>
#include <rendering_engine/gpu/handle.hpp>
#include <rendering_engine/resources/mesh_arena.hpp>

namespace assets
{
    struct mesh_data;
}

namespace assets
{
    struct bvh_triangle;
} // namespace assets

namespace rendering_engine
{
    class cluster_streaming;
    namespace gpu
    {
        struct device;
    }

    /**
     * @brief A vertex/index buffer pair uploaded to the GPU exactly once and
     *        shared between every renderable that references the same key.
     *
     * Produced by @ref asset_cache::get_or_create_mesh from an
     * @c assets::mesh_data and handed out as a @c std::shared_ptr. The
     * destructor releases both GPU buffers on the device the cache created
     * them on, or, for geometry placed in a @ref mesh_arena, returns its
     * ranges to the arena, so the geometry lives exactly as long as the
     * last live handle. This is what lets many instances of identical procedural
     * geometry (the cube lattice, the premade sphere/box renderables) share
     * one upload rather than each uploading its own copy.
     *
     * Non-copyable and non-movable: each GPU buffer has a single owner and is
     * freed exactly once in the destructor.
     */
    struct ALPHA_API mesh_asset
    {
        /** @brief An empty asset whose buffers, once set, belong to @p device. */
        explicit mesh_asset(gpu::device& device);
        ~mesh_asset();

        mesh_asset(const mesh_asset&) = delete;
        mesh_asset& operator=(const mesh_asset&) = delete;
        mesh_asset(mesh_asset&&) = delete;
        mesh_asset& operator=(mesh_asset&&) = delete;

        // The buffers the geometry is drawn from: its own, or the shared
        // buffers of the arena page it was placed in (see @ref arena).
        gpu::buffer vertex_buffer{};
        gpu::buffer index_buffer{};
        uint32_t vertex_count{0};
        // The indices the full mesh draws, from @ref first_index: every
        // index, or the first level's when the geometry has levels of detail.
        uint32_t index_count{0};

        // Where the geometry starts in those buffers, as a draw takes it:
        // its first vertex, in units of @ref vertex_stride, which every
        // index is relative to, and its first index. Both 0 for geometry
        // with buffers of its own.
        int32_t base_vertex{0};
        uint32_t first_index{0};

        // The arena the geometry was placed in, and where, or null for
        // geometry with buffers of its own; the asset keeps the arena alive.
        std::shared_ptr<mesh_arena> arena;
        mesh_arena_allocation allocation{};

        // The levels of detail, finest first, each a run of the geometry's
        // indices from @ref first_index (copied from
        // @c assets::mesh_data::lods); empty for geometry with one level.
        std::vector<assets::mesh_lod> lods;
        // The clusters of the full level, each a run of its indices from
        // @ref first_index (copied from @c assets::mesh_data::clusters),
        // kept on the CPU for the renderer's cluster culling; empty for
        // geometry without clusters.
        std::vector<assets::mesh_cluster> clusters;
        // The clusters' level-of-detail hierarchy (copied from
        // @c assets::mesh_data::cluster_hierarchy), each a run of the
        // geometry's indices from @ref first_index; empty for geometry
        // without one.
        std::vector<assets::mesh_cluster> cluster_hierarchy;
        // The hierarchy's pages (copied from
        // @c assets::mesh_data::cluster_pages), which the cluster page
        // streamer streams; null for geometry without them.
        std::shared_ptr<const assets::cluster_paging> cluster_pages;
        // The signed distance field of the full level (copied from
        // @c assets::mesh_data::distance_field, or built on the job pool
        // and set by @c asset_cache::pump while the renderer's distance
        // fields are on), which the global distance field is composed
        // from; null for geometry without one. Set and read on the main
        // thread only.
        std::shared_ptr<const assets::mesh_distance_field> distance_field;
        // The cards the surface cache captures the full level in (copied
        // from @c assets::mesh_data::surface_cards, or placed on the job
        // pool and set by @c asset_cache::pump while the renderer's dynamic
        // global illumination runs); null for geometry without them. Set
        // and read on the main thread only.
        std::shared_ptr<const std::vector<assets::surface_card>> surface_cards;

        // The triangles of the full level in the geometry's own space, kept
        // while the renderer's path tracer runs (@c asset_cache::set_trace_geometry)
        // for the bounding volume hierarchy it traces on the CPU's side;
        // null for geometry without them. Set and read on the main thread
        // only.
        std::shared_ptr<const std::vector<assets::bvh_triangle>> trace_triangles;
        // The texture coordinates of the corners of each of
        // @ref trace_triangles, u and v of each corner in turn, kept with
        // them where the geometry's records carry texture coordinates; null
        // otherwise. Set and read on the main thread only.
        std::shared_ptr<const std::vector<std::array<float, 6>>> trace_uvs;
        // Where the clusters sit in the arena's cluster buffer
        // (@ref mesh_arena::cluster_buffer), for the GPU culling, and how
        // many: the whole @ref cluster_hierarchy where the geometry has one,
        // else @ref clusters; meaningful only while @ref has_gpu_clusters.
        uint32_t first_cluster{0};

        /** @brief The clusters the GPU culling reads: @ref cluster_hierarchy, or @ref clusters without one. */
        const std::vector<assets::mesh_cluster>& gpu_clusters() const noexcept
        {
            return cluster_hierarchy.empty() ? clusters : cluster_hierarchy;
        }

        /** @brief Whether the clusters are on the GPU, in the arena's cluster buffer. */
        bool has_gpu_clusters() const noexcept
        {
            return !clusters.empty() && arena != nullptr && allocation.clusters.size == gpu_clusters().size();
        }

        // Whether the hierarchy streams (resources/cluster_streaming.hpp):
        // the arena holds only its resident pages, whose clusters' records
        // say where their indices and geometry are, and the whole mesh draws
        // its root page, the coarsest surface. Its draws address the arena
        // page from @ref base_vertex 0.
        bool streamed{false};

        // Set by a path that draws a streamed mesh whole (an instanced draw,
        // a skinned one, or one while cluster culling is off), which its
        // root page alone would draw coarse: the cluster streaming then
        // holds the mesh whole from its next update on.
        mutable std::atomic<bool> wants_whole{false};

        /** @brief Asks, for a streamed mesh, that it be held whole (@ref wants_whole). */
        void ask_whole() const noexcept
        {
            if (streamed)
            {
                wants_whole.store(true, std::memory_order_relaxed);
            }
        }

        /**
         * @brief Whether a mesh shader can draw the clusters: they are on the
         *        GPU with their geometry (@ref pack_cluster_geometry), placed
         *        with the mesh or, for a streamed mesh, with each page.
         */
        bool has_mesh_cluster_geometry() const noexcept
        {
            return has_gpu_clusters() && (allocation.cluster_geometry.size != 0 || streamed);
        }

        // The geometry's lightmap UVs, one per vertex (copied from
        // @c assets::mesh_data::lightmap_uvs), kept on the CPU: the renderer
        // copies them into its baked lighting data when a lightmap first
        // draws the geometry (lighting/baked_lighting.hpp). Empty for
        // geometry without them.
        std::vector<core::math::vec2> lightmap_uvs;

        // Bytes per vertex in @ref vertex_buffer; carried so consumers set their
        // draw-item vertex stride without assuming a fixed vertex format.
        uint32_t vertex_stride{0};

        // Record layout of @ref vertex_buffer, copied from the
        // @c assets::mesh_data that built it. Renderables compare it against
        // the material's @c required_vertex_format before emitting a draw so
        // a pipeline never fetches attributes the record does not carry.
        assets::vertex_format format{assets::vertex_format::custom};

        // Object-space bounds of @ref vertex_buffer, kept on the CPU: the
        // builder-supplied @c assets::mesh_data::bounds when present,
        // otherwise derived from the positions at upload. A mesh proxy
        // transforms it by its world matrix (@ref mesh_proxy::world_bounds),
        // so the passes can frustum-cull it, and world systems (physics
        // collider fitting) read it without touching the GPU buffers. A zero box for empty geometry
        // (which draws nothing anyway).
        core::math::aabb bounds{};

        // For skinned geometry (@c assets::vertex_format::position_uv_normal_tangent_skin),
        // the bind-pose box of the vertices each joint-palette entry moves
        // (see @c assets::compute_joint_bounds), from which a skinned mesh
        // proxy's box under its current palette is derived; empty otherwise.
        std::vector<std::optional<core::math::aabb>> joint_bounds;

        // For geometry with morph targets (@c assets::morphable), the
        // targets' offsets the morph pass blends (morph_deformer.hpp): per
        // target, per vertex, the position, normal and tangent offsets as
        // nine floats (@ref morph_offset_floats), target after target. The
        // vertex buffer is then a buffer of the asset's own, readable as
        // storage. Invalid, with no targets, for any other geometry.
        gpu::buffer morph_offsets{};
        uint32_t morph_target_count{0};

        // How far the targets move the positions with every weight from 0
        // to 1 (@c assets::morph_position_extent), or none. @ref bounds stays
        // the geometry at rest, the box physics and tools size things by; a
        // morphed proxy is culled by the box grown by it
        // (@c morph_cull_bounds), and @ref joint_bounds, which only culling
        // reads, are grown by it.
        std::optional<core::math::aabb> morph_reach;

        // The targets' names, in target order (empty for an unnamed one).
        std::vector<std::string> morph_target_names;

        // Floats per vertex per target in @ref morph_offsets.
        static constexpr uint32_t morph_offset_floats = 9;

        // The structural key @ref asset_cache::get_or_create_mesh cached the
        // asset under, or empty for one made outside the cache. It names the
        // geometry beyond this process: a scene file stores it as the
        // mesh's reference and resolves it through the cache on load.
        std::string key;

    private:
        gpu::device* m_device;
    };

    /**
     * @brief The box a proxy drawing geometry with morph targets is culled
     *        by: @p bounds, the box of the geometry at rest, grown by the
     *        targets' @p reach (@ref mesh_asset::morph_reach), so the morphed
     *        geometry stays inside it for any weights from 0 to 1. @p bounds
     *        as it is without a reach.
     */
    ALPHA_API core::math::aabb morph_cull_bounds(const std::optional<core::math::aabb>& reach,
                                                 const core::math::aabb& bounds);

    /**
     * @brief The offsets of @p data's morph targets as
     *        @ref mesh_asset::morph_offsets holds them: for target @c t and
     *        vertex @c v, the position, normal and tangent offsets at float
     *        @c (t * vertex_count + v) * mesh_asset::morph_offset_floats, a
     *        channel the target does not move as zeros. Empty when @p data is
     *        not @c assets::morphable.
     */
    ALPHA_API std::vector<float> pack_morph_offsets(const assets::mesh_data& data);

    /**
     * @brief Uploads @p data to @p device as a new mesh asset.
     *
     * The asset holds @p data's vertex records, recorded as @p format, and
     * its indices when it carries any; its bounds are the box @p data
     * supplies, else the one around its positions. @p key is recorded as
     * @ref mesh_asset::key: the cache's structural key, or empty for geometry
     * a renderable uploads for itself (a line, a point cloud, a mesh
     * component's own mesh data). With @p arena, indexed geometry is placed
     * in the arena's shared buffers (@ref mesh_asset::base_vertex and
     * @ref mesh_asset::first_index say where) instead of buffers of its own;
     * geometry without indices, or that the arena cannot take, gets its own,
     * and so does geometry with morph targets, whose vertices the morph pass
     * reads as storage (@ref mesh_asset::morph_offsets).
     * With @p streaming as well, geometry whose cluster hierarchy is cut
     * into pages streams (resources/cluster_streaming.hpp) when it can: the
     * arena holds its root page and the pages a view asks for.
     * Returns null, uploading nothing, when @p data holds no whole vertex
     * record.
     */
    /**
     * @brief Whether every mesh uploaded from now on (@ref upload_mesh, the
     *        asset cache's and those a component, a renderable, a terrain, a
     *        water surface or the debris uploads for itself alike) keeps the
     *        triangles of its full level and their texture coordinates on the
     *        CPU's side (@ref keep_trace_geometry), for the path tracer's
     *        software hierarchy: the renderer turns it on while its path
     *        tracer walks that hierarchy (@c asset_cache::set_trace_geometry),
     *        and off at quit. Process-wide, as the engine is one per process.
     */
    ALPHA_API void set_trace_geometry_kept(bool kept) noexcept;

    /** @brief Whether meshes uploaded now keep their triangles (@ref set_trace_geometry_kept). */
    ALPHA_API bool trace_geometry_kept() noexcept;

    /**
     * @brief Keeps @p data's full-level triangles in @p mesh
     *        (@ref mesh_asset::trace_triangles) and their corners' texture
     *        coordinates (@ref mesh_asset::trace_uvs) where its @p format has
     *        them, for indexed geometry of no morph target whose records lead
     *        with a position; leaves @p mesh as it is otherwise.
     */
    ALPHA_API void keep_trace_geometry(mesh_asset& mesh, const assets::mesh_data& data, assets::vertex_format format);

    ALPHA_API std::shared_ptr<mesh_asset> upload_mesh(gpu::device& device,
                                                      const assets::mesh_data& data,
                                                      assets::vertex_format format,
                                                      std::string key = {},
                                                      const std::shared_ptr<mesh_arena>& arena = nullptr,
                                                      cluster_streaming* streaming = nullptr);
} // namespace rendering_engine
