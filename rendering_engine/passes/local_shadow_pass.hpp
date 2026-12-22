// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

#include <core/math/math.hpp>
#include <rendering_engine/gpu/handle.hpp>
#include <rendering_engine/lighting/packed_lights.hpp>
#include <rendering_engine/passes/frame_resources.hpp>
#include <rendering_engine/passes/pass.hpp>
#include <rendering_engine/passes/shadow_atlas.hpp>
#include <rendering_engine/passes/shadow_casters.hpp>
#include <rendering_engine/passes/shadow_settings.hpp>
#include <rendering_engine/render_proxies.hpp>
#include <rendering_engine/renderables/draw_item.hpp>

namespace rendering_engine
{
    /**
     * @brief The local-light shadow pass: every shadowed point, spot and
     *        area light of the view, each in tiles of its own in one depth
     *        atlas.
     *
     * Runs ahead of the @ref scene_pass. The atlas is one square
     * @c depth32_float texture of @ref shadow_settings::atlas_size texels a
     * side, owned by the pass and shared by its views, each of which keeps
     * its own tiles (a @ref shadow_atlas_assignment in its view state, so a
     * light keeps its tiles from one frame to the next). Each frame the
     * pass takes the view's shadow-casting point and spot lights, the most
     * relevant first (@ref view_lights::shadow_casters), up to
     * @ref shadow_settings::max_shadowed_point_lights and
     * @ref shadow_settings::max_shadowed_spot_lights; asks tiles for each
     * (one for a spot light, six for a point light) whose edge halves with
     * the light's rank among the lights of its kind
     * (@ref shadow_atlas_tile_size); and renders the scene's depth from each
     * light that got them into its tiles, through a viewport over each tile
     * in one render pass over the atlas. A tile whose light and casters
     * stayed as they were since the frame before (the same rectangle, the
     * same view, the same draws reaching it, none of which changed:
     * @ref shadow_tile_cache) keeps its depth and is not rendered again,
     * while @ref shadow_settings::cache_static_tiles is set; a tile that is
     * rendered is first cleared on its own, and the whole atlas is cleared
     * when no tile is kept. The atlas is shared by the views, so a view
     * keeps none of its tiles after another view drew into it. A spot light's tile holds a
     * perspective view whose vertical field of view is twice the light's
     * outer cone half-angle, so the tile exactly covers the cone. A point
     * light's six tiles hold the six faces of a cube around it, +X, -X, +Y,
     * -Y, +Z, -Z, each a perspective view a little wider than 90 degrees, so
     * the face proper is surrounded by a band of @ref point_face_guard
     * texels its neighbours also cover and a PCF kernel at the face's edge
     * reads depth from the tile rather than across into another light's.
     * Six tiles rather than a cube-map array: the atlas is one 2D depth
     * texture the RHI renders into a rectangle of and samples like any
     * other, every light's tiles can take the size its priority earns, and
     * a spot light and a point light share the same room. Every view's far plane follows
     * the light's range (a fixed default when the range is 0, "no
     * cutoff"). Spot views draw every face of a caster, as single-sided
     * geometry such as a ground plane must still occlude; point faces draw
     * the faces turned toward the light only, so a light inside a closed
     * mesh (an emissive bulb) does not shadow everything around it. An area
     * light (up to @ref shadow_settings::max_shadowed_area_lights) renders
     * from its centre as a point light does, into tiles of point light
     * size: a tube into a point light's six faces, a rect or a disc into
     * the faces of a cube in its own frame (@ref area_shadow_faces), five
     * for a one-sided one, which lights nothing behind it, six for a
     * two-sided one; with @ref shadow_settings::area_penumbra it also
     * publishes the light's size (@ref area_light_size), by which the lit
     * shaders widen its filter.
     *
     * It publishes the atlas, a storage buffer of the view's tiles
     * (@ref gpu_shadow_tile: each tile's light-space view-projection, its
     * rectangle of the atlas, the receiver bias and the far plane) and, for
     * each light
     * with a tile, its index among the view's packed local lights and its
     * first tile, as @ref frame_resources::local_shadows; the scene pass
     * writes the first tile into the light's entry, binds the atlas and
     * the tiles in its per-frame group, and the lit shaders look each
     * light's shadow up through it. A light without a tile (past the count,
     * or with no room left in the atlas) is lit unshadowed.
     *
     * Like @ref shadow_pass it culls the frame's mesh draws
     * (@ref frame_context::scene_draws) against the world's spatial index,
     * once for every light's frustum together, then each gathered caster
     * against each light's frustum, and draws each light's casters through
     * GPU culling (@ref shadow_culling, one culling view per tile) where the
     * device supports it. Every mesh proxy casts with no per-proxy wiring:
     * the instanced, skinned and alpha-tested twins of the depth-only
     * pipeline cast those draws as the other shadow passes do. A draw also
     * needs @ref mesh_draw::casts_shadow and a @ref mesh_draw::layer_mask
     * that overlaps @ref caster_mask to reach the atlas; both default to
     * "every mesh casts".
     *
     * The map keeps the light's convention, not a view's: near 0 and far 1,
     * cleared to 1 and tested with less.
     */
    struct local_shadow_pass : pass
    {
        // @p settings supplies the atlas size, the tile sizes, the shadowed
        // light counts and the rasteriser slope bias; all are fixed for the
        // pass's lifetime.
        // @p use_gpu_culling draws the casters through GPU culling
        // (@ref shadow_culling) where the device supports it.
        local_shadow_pass(gpu::device& device,
                          const rendering_engine::shadow_settings& settings,
                          bool use_gpu_culling = false);
        ~local_shadow_pass() override;

        local_shadow_pass(const local_shadow_pass&) = delete;
        local_shadow_pass& operator=(const local_shadow_pass&) = delete;

        // Picks the shadowed lights and their tiles, builds and uploads
        // their light-space matrices, culls and collects the casters and
        // publishes the atlas and the tiles (@ref frame_resources::local_shadows)
        // for the scene pass, which prepares after it.
        void prepare(const frame_context& ctx) override;

        // Clears the atlas and draws into each tile the casters
        // @ref prepare found reaching its light.
        void record(gpu::command_encoder& encoder, const frame_context& ctx) override;

        const char* name() const override
        {
            return builtin_passes::local_shadow;
        }

        void declare_io(pass_io_builder& io) const override
        {
            io.write(frame_resources::local_shadows);
        }

        // Layer bits this pass accepts casters from, on top of the
        // existing @ref mesh_draw::casts_shadow filter: a mesh draw
        // whose layer_mask shares no bit with this mask casts no shadow
        // through it. Defaults to @ref layer_all, so nothing changes until
        // a caller narrows it.
        void set_caster_mask(uint32_t mask) noexcept;
        uint32_t caster_mask() const noexcept;

        // The atlas's edge, in texels: the setting, rounded down to a power
        // of two and clamped to the device's limit.
        uint32_t atlas_size() const noexcept
        {
            return m_atlas_size;
        }

        /**
         * @brief The texels around a point light's cube face in its tile:
         *        the face's view is widened so the face proper lies this far
         *        inside the tile's edges on every side.
         */
        static constexpr uint32_t point_face_guard = 2;

    private:
        struct view_state;

        // The depth-only pipelines one kind of light's tiles draw their
        // casters with: the single-draw one and its instanced, skinned and
        // alpha-tested twins, all with one rasteriser state.
        struct caster_pipelines
        {
            gpu::pipeline single{};
            instanced_shadow_pipeline instanced{};
            skinned_shadow_pipeline skinned{};
            // Built on the first alpha-tested caster (see shadow_casters.hpp).
            alpha_tested_shadow_pipeline alpha_tested{};
        };

        // One tile this frame: where it lies, the view it holds and the
        // pipelines its casters draw with.
        struct tile_view
        {
            shadow_atlas_tile tile{};
            core::math::mat4 view_projection{};
            core::math::frustum frustum{};
            uint32_t light_offset{0};
            caster_pipelines* pipelines{nullptr};
        };

        // Builds @p out over the pass's layouts with @p rasterizer and the
        // rest of the depth-only state every tile shares.
        void create_pipelines(caster_pipelines& out,
                              const gpu::rasterizer_state& rasterizer,
                              const gpu::depth_bias_state& depth_bias);
        void destroy_pipelines(caster_pipelines& pipelines);

        // The words of caster @p item (of @ref m_items) its tiles' caster
        // signatures fold in (shadow_caster_signature).
        std::array<uint64_t, 6> caster_words(std::size_t item) const noexcept;

        // Adds a tile holding @p view_projection, its light block in the
        // frame @p ctx describes, its entry in the tiles buffer (with
        // @p far_plane) and its culling view.
        void add_tile(const shadow_atlas_tile& tile,
                      const core::math::mat4& view_projection,
                      float far_plane,
                      caster_pipelines& pipelines,
                      const frame_context& ctx);

        // The device this pass creates its resources on and releases them
        // through; handed in by the renderer and outlives the pass.
        gpu::device* m_device{nullptr};

        // Per tile of this frame, whether it keeps the depth it holds, and
        // the culling view of each tile that is drawn.
        std::vector<uint8_t> m_tile_kept;
        std::vector<uint32_t> m_tile_view;
        uint32_t m_tiles_kept{0};

        // Publishes this frame's atlas and tiles
        // (@ref frame_resources::local_shadows); the end of every prepare().
        void publish(const frame_context& ctx, const view_state& state) const;

        // What the settings fix for the pass's lifetime.
        uint32_t m_atlas_size{0};
        uint32_t m_spot_tile_size{0};
        uint32_t m_point_tile_size{0};
        uint32_t m_min_tile_size{0};
        uint32_t m_max_spot_lights{0};
        uint32_t m_max_point_lights{0};
        uint32_t m_max_area_lights{0};
        bool m_area_penumbra{true};
        bool m_cache_tiles{true};

        // The view state whose tiles the atlas holds: the one that drew into
        // it last. Another view's tiles are all drawn again.
        const void* m_atlas_writer{nullptr};

        // Clears one tile: the fullscreen triangle at the far depth.
        gpu::buffer m_clear_vertices{};
        gpu::shader_module m_clear_shader{};
        gpu::pipeline m_clear_pipeline{};

        // The depth atlas and the depth-only target over it. The atlas is
        // owned here (the target imports it), so it is released after it.
        gpu::texture m_atlas{};
        gpu::render_target m_target{};

        gpu::shader_module m_vertex_shader{};

        // What a spot light's tile draws with (both faces of every
        // triangle) and what a point light's tiles draw with (the faces
        // turned toward the light).
        caster_pipelines m_spot_pipelines{};
        caster_pipelines m_point_pipelines{};

        // Per-tile bind group (slot 0): the light-space view-projection at
        // binding 0, over the device's upload buffer and bound with each
        // tile's offset. The model matrix is each caster's draw record,
        // read through the draw-data group at slot 1.
        gpu::bind_group_layout m_light_layout{};
        // The draw-data group's layout (slot 1 of every caster pipeline).
        gpu::bind_group_layout m_draw_layout{};
        gpu::bind_group m_light_bind_group{};

        // This frame's tiles, in the order prepare() planned them, and their
        // entries in the tiles buffer.
        std::vector<tile_view> m_tiles;
        std::vector<gpu_shadow_tile> m_tile_entries;

        // Reused across frames so the allocations persist. The casters
        // collected once per frame, with their bounds, and the tiles each
        // reaches.
        std::vector<draw_item> m_items;
        std::vector<core::math::aabb> m_item_bounds;
        std::vector<uint8_t> m_item_bounded;
        // The draw each item came from, whose clusters the culling casts.
        std::vector<shadow_caster_clusters> m_item_clusters;
        // Beside @ref m_items: whether each caster changed since the frame
        // before (mesh_draw::changed), and its proxy's handle index.
        std::vector<uint8_t> m_item_changed;
        std::vector<uint32_t> m_item_proxies;
        // The view-projections of the tiles drawn this frame, one culling
        // view each.
        std::vector<core::math::mat4> m_drawn_view_projections;
        // Per tile, the casters reaching it, as indices into m_items.
        std::vector<std::vector<uint32_t>> m_tile_items;

        // The marks of this frame's spatial-index query (scene_index::query),
        // indexed by proxy handle index.
        std::vector<uint8_t> m_marks;

        // The shadowed lights asking for a tile this frame, and the
        // requests and grants of their assignment, at the same indices.
        std::vector<const local_shadow_caster*> m_casters;
        std::vector<shadow_atlas_request> m_requests;
        std::vector<shadow_atlas_grant> m_grants;

        // The view being drawn's culling (its view state's), picked by
        // prepare(), and whether a view's culling runs on the GPU.
        shadow_culling* m_culling{nullptr};
        bool m_use_gpu_culling{false};

        uint32_t m_culled{0};
        uint32_t m_caster_mask{layer_all};
    };
} // namespace rendering_engine
