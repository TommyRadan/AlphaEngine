// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#pragma once

#include <cstdint>
#include <vector>

#include <core/math/math.hpp>
#include <rendering_engine/gpu/handle.hpp>
#include <rendering_engine/passes/frame_resources.hpp>
#include <rendering_engine/passes/pass.hpp>
#include <rendering_engine/passes/shadow_casters.hpp>
#include <rendering_engine/passes/shadow_settings.hpp>
#include <rendering_engine/render_proxies.hpp>
#include <rendering_engine/renderables/draw_item.hpp>

namespace rendering_engine
{
    /**
     * @brief Spot-light shadow-map pass.
     *
     * Runs ahead of the @ref scene_pass and renders the scene's depth from
     * the view's most relevant shadow-casting @ref spot_light's point of
     * view (@ref view_lights::shadow_casters) into a
     * single off-screen depth-only @c depth32_float target (a perspective
     * map, unlike the directional pass's auto-fitted orthographic
     * cascades), sized by @c rendering_engine::shadow_settings::resolution.
     * The vertical field of view is twice the caster's outer cone
     * half-angle, so the map exactly covers the cone, and the far plane
     * follows the caster's @ref spot_light::range (a fixed default when
     * the range is 0, "no cutoff"). It publishes the depth texture with
     * the light-space view-projection matrix as
     * @ref frame_resources::spot_shadow, which the @ref scene_pass hands
     * the lit materials through its per-frame bind group, and the lit
     * fragment shaders sample it to occlude that light's contribution.
     *
     * Like @ref shadow_pass and @ref point_shadow_pass it culls the
     * frame's mesh draws (@ref frame_context::scene_draws) and reads the
     * draw record each points at (or, for an instanced batch, reads its
     * per-instance transform stream through the instanced pipeline twin, and
     * poses a skinned one by its joint palette through the skinned twin),
     * so every mesh proxy casts with no per-proxy wiring; only the
     * depth-only pipeline (vertex stage only, rasteriser depth bias
     * against acne) and the light-space matrix differ. When no spot light
     * has @c cast_shadow set the pass still clears the map and publishes
     * it as inactive (@ref spot_shadow_data::active) so the lit shaders
     * fall back to unshadowed lighting. A draw also needs @ref mesh_draw::casts_shadow and a
     * @ref mesh_draw::layer_mask that overlaps @ref caster_mask to reach
     * the map; both default to "every mesh casts".
     */
    struct spot_shadow_pass : pass
    {
        // @p settings supplies the map resolution and the rasteriser slope
        // bias; both are fixed for the pass's lifetime.
        // @p use_gpu_culling draws the casters through GPU culling
        // (@ref shadow_culling) where the device supports it.
        spot_shadow_pass(gpu::device& device,
                         const rendering_engine::shadow_settings& settings,
                         bool use_gpu_culling = false);
        ~spot_shadow_pass() override;

        spot_shadow_pass(const spot_shadow_pass&) = delete;
        spot_shadow_pass& operator=(const spot_shadow_pass&) = delete;

        // Finds the caster, builds and uploads its light-space matrix,
        // culls and collects the casters and publishes the map and the
        // matrix (@ref frame_resources::spot_shadow) for the scene pass,
        // which prepares after it.
        void prepare(const frame_context& ctx) override;

        // Clears the map and draws the casters @ref prepare collected.
        void record(gpu::command_encoder& encoder, const frame_context& ctx) override;

        const char* name() const override
        {
            return builtin_passes::spot_shadow;
        }

        void declare_io(pass_io_builder& io) const override
        {
            io.write(frame_resources::spot_shadow);
        }

        // Layer bits this pass accepts casters from, on top of the
        // existing @ref mesh_draw::casts_shadow filter: a mesh draw
        // whose layer_mask shares no bit with this mask casts no shadow
        // through it. Defaults to @ref layer_all, so nothing changes until
        // a caller narrows it.
        void set_caster_mask(uint32_t mask) noexcept;
        uint32_t caster_mask() const noexcept;

    private:
        // The device this pass creates its resources on and releases them
        // through; handed in by the renderer and outlives the pass.
        gpu::device* m_device{nullptr};

        // Publishes this frame's map and matrix
        // (@ref frame_resources::spot_shadow); the end of every prepare().
        void publish(const frame_context& ctx) const;

        // Off-screen depth-only shadow-map target (the sampled
        // @c depth32_float attachment is its only attachment) and the
        // depth-only pipeline that fills it.
        gpu::render_target m_target{};
        gpu::texture m_depth_texture{};
        gpu::shader_module m_vertex_shader{};
        gpu::pipeline m_pipeline{};

        // The instanced twin of @ref m_pipeline for instanced casters;
        // shares the fragment stage, the light layout and the
        // fixed-function state.
        instanced_shadow_pipeline m_instanced{};
        // Built on the first alpha-tested caster (see shadow_casters.hpp).
        alpha_tested_shadow_pipeline m_alpha_tested{};

        // The skinned twin of @ref m_pipeline for skinned casters.
        skinned_shadow_pipeline m_skinned{};

        // Per-light bind group (slot 0): the light-space view-projection
        // matrix at binding 0. The model matrix is each caster's draw
        // record, read through the draw-data group at slot 1.
        gpu::bind_group_layout m_light_layout{};
        // The draw-data group's layout (slot 1 of every caster pipeline).
        gpu::bind_group_layout m_draw_layout{};
        // Over the device's upload buffer, bound with this frame's
        // view-projection block at m_light_offset.
        gpu::bind_group m_light_bind_group{};
        uint32_t m_light_offset{0};

        // Reused across frames so the allocation persists. Collected by
        // prepare(), drawn by record().
        std::vector<draw_item> m_items;

        // The marks of this frame's spatial-index query (scene_index::query),
        // indexed by proxy handle index.
        std::vector<uint8_t> m_marks;

        // The casters' world bounds, beside @ref m_items, and the GPU
        // culling they are drawn through.
        std::vector<core::math::aabb> m_item_bounds;
        std::vector<uint8_t> m_item_bounded;
        std::vector<uint32_t> m_reaching;
        // The view being drawn's culling (its view state's), picked by
        // prepare(), and whether a view's culling runs on the GPU.
        shadow_culling* m_culling{nullptr};
        bool m_use_gpu_culling{false};

        core::math::mat4 m_light_view_projection{};
        bool m_has_shadow{false};
        int m_shadow_spot_index{-1};
        uint32_t m_culled{0};
        uint32_t m_caster_mask{layer_all};
    };
} // namespace rendering_engine
