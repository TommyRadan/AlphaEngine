// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file mesh_draws.hpp
 * @brief The per-frame draw lists built once per frame from the
 *        render_world's mesh proxies — the one the scene, depth pre-pass and
 *        shadow passes cull, and the debug overlay's — and the GPU resources
 *        the renderer keeps per proxy to draw them.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

#include <core/export.hpp>
#include <core/math/aabb.hpp>
#include <core/math/mat4.hpp>
#include <rendering_engine/draw_records.hpp>
#include <rendering_engine/gpu/handle.hpp>
#include <rendering_engine/mesh_lod.hpp>
#include <rendering_engine/mesh_proxy.hpp>
#include <rendering_engine/morph_deformer.hpp>
#include <rendering_engine/renderables/draw_data.hpp>
#include <rendering_engine/renderables/draw_item.hpp>
#include <rendering_engine/wireframe_edges.hpp>

namespace rendering_engine
{
    class baked_lighting;

    namespace gpu
    {
        struct device;
        struct command_encoder;
    } // namespace gpu

    struct render_world;

    /**
     * @brief One mesh proxy's part of the frame: its draw, and what the
     *        passes cull it by.
     *
     * There is one per proxy, in the world's proxy order, in the list of the
     * passes that draw it (@ref mesh_description::overlay), whether or not it
     * draws this frame, so every pass counts and walks the proxies exactly as
     * they are ordered.
     */
    struct mesh_draw
    {
        // The draw, meaningful only when @ref drawable. Its draw index
        // names its record in the frame's draw-data buffer.
        draw_item item{};

        // The edges of @ref item's triangles as a line list, on a device
        // that rasterizes no polygon as lines, for a draw whose material is
        // a wireframe (wireframe_edges.hpp); invalid otherwise. The passes
        // that draw the material's own pipelines draw them through
        // @ref drawn_item, the shadow casters @ref item's triangles.
        gpu::buffer wireframe_edges{};
        uint32_t wireframe_edge_count{0};

        // The proxy's culling box (@ref mesh_proxy::cull_bounds), meaningful
        // only when @ref bounded; a proxy without bounds is never culled. A
        // proxy whose material skins its vertices is bounded by
        // @ref skinned_bounds, not by its bind-pose box.
        core::math::aabb bounds{};
        bool bounded{false};

        // The object-space bounds of the geometry an instanced draw repeats,
        // which the scene pass places by each instance's matrix to cull the
        // instances one by one (instance_culling.hpp); empty for any other
        // draw.
        core::math::aabb geometry_bounds{};

        // The draw's clusters, when it draws the full level of rigid,
        // placed geometry whose clusters are on the GPU
        // (@ref mesh_asset::has_gpu_clusters): the buffer they are in, the
        // first of them and how many, and the world matrix the GPU culling
        // places them by. @ref cluster_count is 0 for any other draw, which
        // is culled whole.
        gpu::buffer cluster_buffer{};
        // The arena's cluster geometry buffer, which a mesh stage draws the
        // clusters from, or an invalid handle where the clusters have no
        // geometry (@ref mesh_asset::has_mesh_cluster_geometry).
        gpu::buffer cluster_geometry_buffer{};
        uint32_t first_cluster{0};
        uint32_t cluster_count{0};
        core::math::mat4 world{};

        // Whether the world matrix scales every axis alike, so a cluster's
        // backface cone holds in world space as it does in the geometry's.
        bool uniform_scale{false};

        // The distance past which an instanced draw's instances are culled
        // one by one (@ref mesh_description::instance_cull_distance); 0
        // for none.
        float instance_cull_distance{0.0f};

        // The length of the world matrix's longest axis, which a cluster's
        // level-of-detail error and sphere are scaled by to world units.
        float world_scale{1.0f};

        // The proxy's handle index: the id the render world's spatial index
        // (@ref render_world::spatial_index) holds a bounded scene proxy
        // under, and so the slot of a query's marks that says whether it
        // passed.
        uint32_t proxy_index{0};

        // The proxy's layer bits.
        uint32_t layer_mask{0};

        // Whether the shadow passes draw it as an occluder (a skinned one
        // through their skinned depth-only pipeline).
        bool casts_shadow{false};

        // Whether @ref item is a draw: the proxy is visible, has geometry, a
        // material its vertex format suits, and (when skinned) a palette, and
        // an instanced one has instances to draw.
        bool drawable{false};

        // Whether the draw moved since the previous frame: its world matrix
        // or its joint palette changed (@ref draw_data_flags::moved). The
        // velocity pass writes object motion for these draws only; every
        // other pixel moves with the camera. An instanced draw never
        // reports motion: its per-instance transforms keep no history.
        bool moved{false};

        // Whether what the draw puts on screen may differ from the frame
        // before, whatever the view: the proxy was created, placed, given a
        // new description or joint palette, or moved the frame before, or an
        // instanced one had instances or draw arguments written. A shadow
        // pass keeps a tile's depth only while no caster reaching it
        // changed.
        bool changed{false};
    };

    /**
     * @brief The item a pass draws @p draw's material's own pipelines with:
     *        @ref mesh_draw::item, over its wireframe edges where it has them.
     */
    inline draw_item drawn_item(const mesh_draw& draw)
    {
        draw_item item = draw.item;
        if (draw.wireframe_edges.valid())
        {
            item.index_buffer = draw.wireframe_edges;
            item.index_format = gpu::index_format::uint32;
            item.first_index = 0;
            item.index_count = draw.wireframe_edge_count;
            item.wireframe_edges = true;
        }
        return item;
    }

    /**
     * @brief Builds the frame's @ref mesh_draw lists from a world's mesh
     *        proxies and keeps the GPU resources those draws bind.
     *
     * Owned by the renderer, which calls @ref build once per frame inside the
     * device's frame bracket, before any pass prepares. Everything the draws
     * read comes from the proxies, captured by the render extraction before
     * the frame: the geometry and material, the placement, the instance
     * snapshot and the joint palette.
     *
     * The draw records (@ref gpu_draw_data) are a **resident GPU scene**:
     * one per proxy slot, at the proxy handle's index, which is also each
     * draw's @ref draw_item::draw_index, kept in a draw-data buffer that
     * lives across frames. A slot's record is rebuilt only when what it is
     * made from may have changed: its proxy is new to the slot, the world
     * queued it as changed (@ref render_world::changed_meshes: placed,
     * redescribed or re-skinned), it moved the frame before (its previous
     * matrix catches up with its current one), or it is skinned (its
     * palettes land in this frame's joint buffer). A record that did
     * not change stays clean, and only the dirty slots are written to the
     * buffer, in merged runs (@ref draw_record_table), so a still scene
     * uploads nothing; the buffer grows, and is refilled whole, when a slot
     * past its end appears. A skinned draw's palettes are appended to the
     * frame's joint buffer, which is rewritten every frame. The one
     * draw-data group over the two buffers (@ref draw_data_layout_descriptor)
     * is every mesh draw's @ref draw_item::per_draw_bind_group, rebuilt
     * when a buffer is reallocated. An instanced draw's record is unused:
     * its transforms travel in its per-instance stream.
     *
     * The per-proxy resources — an instanced proxy's per-instance stream
     * and indirect record, and a morphed proxy's vertex stream — are brought
     * up to date from the proxy here, once per frame, so no pass writes GPU
     * memory while it builds its draws, and are released once their proxy is
     * gone.
     *
     * A proxy whose geometry has morph targets draws, while a weight moves
     * one, from the stream its @ref morph_deformer blends them into
     * (@ref draw_item::vertex_buffer names it), which @ref record_morphs
     * writes before any pass draws; one at rest draws its geometry's own
     * buffer.
     */
    class ALPHA_API mesh_draw_builder
    {
    public:
        mesh_draw_builder() = default;
        ~mesh_draw_builder() = default;

        mesh_draw_builder(const mesh_draw_builder&) = delete;
        mesh_draw_builder& operator=(const mesh_draw_builder&) = delete;

        /**
         * @brief Updates the per-proxy resources on @p device from @p world's
         *        proxies and rebuilds the draw lists, one entry per proxy.
         *        The proxies' culling boxes are read as they are, so the
         *        world's spatial index is brought up to date first
         *        (@ref render_world::update_spatial_index). A draw's record
         *        places its lightmap where @p baked_lighting, updated for the
         *        frame first, says it is.
         */
        void build(render_world& world,
                   gpu::device& device,
                   const lod_view& lod,
                   const baked_lighting* baked_lighting = nullptr);

        /**
         * @brief Whether the draws @ref build makes carry their clusters
         *        (@ref mesh_draw::cluster_count), for the passes' GPU culling
         *        to cull them one by one (graphics_settings::cluster_culling).
         */
        void set_cluster_culling(bool enabled) noexcept
        {
            m_cluster_culling = enabled;
        }

        /**
         * @brief Whether the clustered draws carry the geometry a mesh stage
         *        draws their clusters from (@ref mesh_draw::cluster_geometry_buffer),
         *        so the scene pass draws them through mesh shaders where the
         *        device has them (graphics_settings::mesh_shaders).
         */
        void set_mesh_shaders(bool enabled) noexcept
        {
            m_mesh_shaders = enabled;
        }

        /**
         * @brief This frame's draws for the scene, depth pre-pass and shadow
         *        passes, in the world's proxy order.
         */
        std::span<const mesh_draw> scene_draws() const noexcept
        {
            return m_scene_draws;
        }

        /** @brief The buffer of every draw's record (@ref gpu_draw_data), as this frame's build left it. */
        gpu::buffer draws_buffer() const noexcept
        {
            return m_draws_buffer;
        }

        /** @brief This frame's debug-overlay draws, in the world's proxy order. */
        std::span<const mesh_draw> overlay_draws() const noexcept
        {
            return m_overlay_draws;
        }

        /**
         * @brief Builds what the builder needs on @p device before the first
         *        frame (the morph kernel, see @ref morph_deformer::init).
         */
        void init(gpu::device& device);

        /**
         * @brief Records the morph pass of this frame's draws (see
         *        @ref morph_deformer) into @p encoder: the renderer calls it
         *        once per frame after @ref build, before any pass records.
         */
        void record_morphs(gpu::command_encoder& encoder);

        /**
         * @brief Records the dispatches that write the wireframe edges of
         *        the runs the frame's draws asked for first (@ref wireframe_edges)
         *        into @p encoder, which draws read from the next frame on: the
         *        renderer calls it beside @ref record_morphs.
         */
        void record_wireframe_edges(gpu::device& device, gpu::command_encoder& encoder);

        /** @brief Releases every per-proxy resource on @p device. */
        void release(gpu::device& device);

    private:
        bool m_cluster_culling{true};
        bool m_mesh_shaders{true};
        // What the renderer keeps for the proxy whose handle has index i,
        // at m_resources[i]; @ref generation tells which proxy of that slot
        // they belong to.
        struct proxy_resources
        {
            uint32_t generation{0};

            // The level of detail the proxy drew with last frame.
            uint32_t lod{0};

            // An instanced proxy's per-instance stream (records it has room
            // for) and its indirect record, with the arguments last written
            // into it.
            gpu::buffer instance_buffer{};
            uint32_t instance_capacity{0};
            // The stream's record stride, and for a GPU-animated draw the
            // vertex base its records carry (animated_instances.hpp).
            uint32_t instance_stride{0};
            uint32_t instance_vertex_base{0};
            gpu::buffer indirect_buffer{};
            mesh_indirect_args indirect_args{};
            bool indirect_written{false};

            // Whether a skinned proxy without a palette has been reported.
            bool missing_joints_reported{false};

            // Whether the slot's draw record was built for this proxy, and
            // whether the world reported the proxy changed since.
            bool record_built{false};
            bool record_stale{false};

            // Where the record last placed the proxy's lightmap, or none.
            std::optional<baked_lighting_placement> lightmap;
        };

        // Brings @p resources up to date with an instanced proxy's snapshot;
        // false when there is nothing to draw.
        static bool sync_instances(gpu::device& device,
                                   mesh_proxy& proxy,
                                   proxy_resources& resources,
                                   std::vector<core::math::vec4>& scratch);

        // Appends a skinned proxy's palette, and its previous one when the
        // skin moved, to @ref m_joint_matrices and points @p record at them;
        // false when there is nothing to draw with.
        bool append_joints(const mesh_proxy& proxy, proxy_resources& resources, gpu_draw_data& record);

        // Makes what @p proxy is drawn with this frame its previous state
        // (@ref mesh_proxy::previous_world, @ref mesh_proxy::previous_joints)
        // for the next one.
        static void advance_history(mesh_proxy& proxy);

        // Uploads the dirty records of @ref m_records and the whole of
        // @ref m_joint_matrices, growing the buffers (refilling the draw
        // buffer and rebuilding @ref m_draw_group over them) when they are
        // too small; false when a buffer could not be allocated.
        bool upload_draw_data(gpu::device& device);

        static void release(gpu::device& device, proxy_resources& resources);

        std::vector<proxy_resources> m_resources;
        std::vector<mesh_draw> m_scene_draws;
        std::vector<mesh_draw> m_overlay_draws;

        // The draw records, one per proxy slot, and this frame's joint
        // palettes, in the order the skinned draws were built.
        draw_record_table m_records;
        std::vector<draw_record_table::range> m_dirty_ranges;
        std::vector<core::math::mat4> m_joint_matrices;
        // The packed records of a GPU-animated draw's upload, kept between frames.
        std::vector<core::math::vec4> m_instance_scratch;

        // The buffers they are uploaded into (records and matrices each has
        // room for), the layout of the draw-data group and the group over
        // the two buffers.
        gpu::buffer m_draws_buffer{};
        std::size_t m_draws_capacity{0};
        gpu::buffer m_joints_buffer{};
        std::size_t m_joints_capacity{0};
        gpu::bind_group_layout m_draw_layout{};
        gpu::bind_group m_draw_group{};

        // The morphed proxies' vertex streams and the pass that writes them.
        morph_deformer m_morphs;
        wireframe_edges m_wireframe_edges;
    };
} // namespace rendering_engine
