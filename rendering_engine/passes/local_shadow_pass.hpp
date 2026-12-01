// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#pragma once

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
     * @brief The local-light shadow pass: every shadowed spot light of the
     *        view, each in its own tile of one depth atlas.
     *
     * Runs ahead of the @ref scene_pass. The atlas is one square
     * @c depth32_float texture of @ref shadow_settings::atlas_size texels a
     * side, owned by the pass and shared by its views, each of which keeps
     * its own tiles (a @ref shadow_atlas_assignment in its view state, so a
     * light keeps its tile from one frame to the next). Each frame the pass
     * takes the view's shadow-casting spot lights, the most relevant first
     * (@ref view_lights::shadow_casters), up to
     * @ref shadow_settings::max_shadowed_spot_lights; asks a tile for each,
     * whose edge halves with the light's rank (@ref shadow_atlas_tile_size);
     * and renders the scene's depth from each light that got one into its
     * tile, through a viewport and scissor over the tile in one render pass
     * that clears the atlas. A spot light's tile holds a perspective view
     * whose vertical field of view is twice the light's outer cone
     * half-angle, so the tile exactly covers the cone, and whose far plane
     * follows the light's @ref spot_light::range (a fixed default when the
     * range is 0, "no cutoff").
     *
     * It publishes the atlas, a storage buffer of the view's tiles
     * (@ref gpu_shadow_tile: each tile's light-space view-projection, its
     * rectangle of the atlas and the receiver bias) and, for each light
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
     */
    struct local_shadow_pass : pass
    {
        // @p settings supplies the atlas size, the tile sizes, the shadowed
        // light count and the rasteriser slope bias; all are fixed for the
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

    private:
        struct view_state;

        // One tile this frame: the light it shadows and where it lies.
        struct tile_view
        {
            shadow_atlas_tile tile{};
            core::math::mat4 view_projection{};
            core::math::frustum frustum{};
            uint32_t light_offset{0};
        };

        // The device this pass creates its resources on and releases them
        // through; handed in by the renderer and outlives the pass.
        gpu::device* m_device{nullptr};

        // Publishes this frame's atlas and tiles
        // (@ref frame_resources::local_shadows); the end of every prepare().
        void publish(const frame_context& ctx, const view_state& state) const;

        // What the settings fix for the pass's lifetime.
        uint32_t m_atlas_size{0};
        uint32_t m_spot_tile_size{0};
        uint32_t m_min_tile_size{0};
        uint32_t m_max_spot_lights{0};

        // The depth atlas and the depth-only target over it. The atlas is
        // owned here (the target imports it), so it is released after it.
        gpu::texture m_atlas{};
        gpu::render_target m_target{};

        gpu::shader_module m_vertex_shader{};
        gpu::pipeline m_pipeline{};

        // The instanced twin of @ref m_pipeline for instanced casters;
        // shares the fixed-function state.
        instanced_shadow_pipeline m_instanced{};
        // Built on the first alpha-tested caster (see shadow_casters.hpp).
        alpha_tested_shadow_pipeline m_alpha_tested{};
        // The skinned twin of @ref m_pipeline for skinned casters.
        skinned_shadow_pipeline m_skinned{};

        // Per-tile bind group (slot 0): the light-space view-projection at
        // binding 0, over the device's upload buffer and bound with each
        // tile's offset. The model matrix is each caster's draw record,
        // read through the draw-data group at slot 1.
        gpu::bind_group_layout m_light_layout{};
        // The draw-data group's layout (slot 1 of every caster pipeline).
        gpu::bind_group_layout m_draw_layout{};
        gpu::bind_group m_light_bind_group{};

        // This frame's tiles, in the order prepare() planned them, and their
        // view-projections, one culling view each.
        std::vector<tile_view> m_tiles;
        std::vector<core::math::mat4> m_view_projections;
        std::vector<gpu_shadow_tile> m_tile_entries;

        // Reused across frames so the allocations persist. The casters
        // collected once per frame, with their bounds, and the tiles each
        // reaches.
        std::vector<draw_item> m_items;
        std::vector<core::math::aabb> m_item_bounds;
        std::vector<uint8_t> m_item_bounded;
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
