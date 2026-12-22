// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

#include <core/math/math.hpp>
#include <rendering_engine/gpu/handle.hpp>
#include <rendering_engine/passes/frame_resources.hpp>
#include <rendering_engine/passes/pass.hpp>
#include <rendering_engine/passes/shadow_casters.hpp>
#include <rendering_engine/passes/shadow_settings.hpp>
#include <rendering_engine/passes/translucent_shadow.hpp>
#include <rendering_engine/render_proxies.hpp>
#include <rendering_engine/renderables/draw_item.hpp>

namespace rendering_engine
{
    /**
     * @brief Directional-light cascaded shadow-map pass.
     *
     * Runs ahead of the @ref scene_pass and renders the scene's depth
     * from the first shadow-casting @ref directional_light's point of
     * view into one @c depth32_float 2D-array texture, one layer per
     * cascade, each layer filled through its own depth-only target. It
     * publishes that array, its comparison sampler, the per-cascade
     * light-space matrices, split depths and biases as
     * @ref frame_resources::directional_shadow, which the @ref scene_pass
     * hands the lit materials through its per-frame bind group; the lit
     * fragment shaders pick a cascade by view depth, cross-fade across a
     * small band before each split, and filter with hardware PCF.
     *
     * With a camera attached (@ref frame_context::active_camera) its view
     * depth, from the near plane out to the configured shadow distance,
     * is split into slices by a log / uniform blend. Each slice is
     * enclosed in its bounding sphere — rotation-invariant, so a cascade
     * does not pulse as the camera turns — and gets an orthographic box
     * along the light direction whose centre is snapped to whole texels
     * so its edges do not crawl as the camera moves. The box reaches
     * back toward the light far enough to hold every caster whose bounds
     * overlap it, and a caster whose bounds cannot reach a cascade is
     * culled for that cascade. With no camera a single cascade falls back
     * to a fixed box centred on the world origin. When no directional
     * light has @c cast_shadow set the pass still clears the layers and
     * publishes the map as inactive
     * (@ref directional_shadow_data::active) so the lit shaders fall back
     * to unshadowed lighting.
     *
     * The pass culls the same mesh draws as the @ref scene_pass
     * (@ref frame_context::scene_draws) and reads the same draw record
     * each points at, so every mesh proxy casts without any per-proxy
     * wiring; only the depth-only pipeline (vertex stage only, rasteriser
     * depth bias against acne) and the light-space matrices differ.
     * Instanced batches cast through the instanced twin of that pipeline,
     * which reads their per-instance transform stream, and skinned casters
     * through its skinned twin, which poses them by their joint palette
     * (see @ref shadow_caster_dispatch). A draw also needs
     * @ref mesh_draw::casts_shadow and a @ref mesh_draw::layer_mask that
     * overlaps @ref caster_mask to reach the map; both default to "every
     * mesh casts".
     *
     * A transparent caster casts its translucent shadow
     * (@ref material::translucent_shadow, @c passes/translucent_shadow.hpp):
     * a dithered one through the alpha-tested pipelines' dithered twins,
     * and a coloured one into a transmittance map beside the cascades
     * instead of their depth: an @ref translucent_shadow_format 2D array
     * at a texel per @ref translucent_shadow_downscale of the cascades' a
     * side, a layer each, created on the first coloured caster and cleared
     * to let all the light through on every frame that draws one, which
     * the lit shaders filter the light by behind those casters
     * (@ref directional_shadow_data::transmittance). A coloured caster its
     * template cannot draw there casts dithered.
     *
     * The map keeps the light's convention, not a view's: near 0 and far 1,
     * cleared to 1 and tested with less.
     */
    struct shadow_pass : pass
    {
        // @p settings supplies the map resolution, the shadow distance,
        // the cascade count, the receiver and slope biases and the PCF
        // kernel; they are fixed for the pass's lifetime.
        // @p use_gpu_culling draws the casters through GPU culling
        // (@ref shadow_culling) where the device supports it.
        shadow_pass(gpu::device& device,
                    const rendering_engine::shadow_settings& settings,
                    bool use_gpu_culling = false);
        ~shadow_pass() override;

        shadow_pass(const shadow_pass&) = delete;
        shadow_pass& operator=(const shadow_pass&) = delete;

        // Finds the caster, fits the cascades to the frame's camera,
        // culls and collects the casters, uploads each active cascade's
        // matrix and publishes the map and the fit
        // (@ref frame_resources::directional_shadow) for the scene pass,
        // which prepares after it.
        void prepare(const frame_context& ctx) override;

        // Clears every cascade layer and draws the casters @ref prepare
        // collected into the active ones.
        void record(gpu::command_encoder& encoder, const frame_context& ctx) override;

        const char* name() const override
        {
            return builtin_passes::shadow;
        }

        void declare_io(pass_io_builder& io) const override
        {
            io.write(frame_resources::directional_shadow);
        }

        // Layer bits this pass accepts casters from, on top of the
        // existing @ref mesh_draw::casts_shadow filter: a mesh draw
        // whose layer_mask shares no bit with this mask casts no shadow
        // through it. Defaults to @ref layer_all, so nothing changes until
        // a caller narrows it.
        void set_caster_mask(uint32_t mask) noexcept;
        uint32_t caster_mask() const noexcept;

    private:
        // Creates the transmittance map and its targets, once.
        void create_transmittance_map();

        // Draws this frame's coloured casters into the transmittance map.
        void record_transmittance(gpu::command_encoder& encoder);

        // The device this pass creates its resources on and releases them
        // through; handed in by the renderer and outlives the pass.
        gpu::device* m_device{nullptr};

        // One shadow caster's slice of @ref m_items and the cascades its
        // bounds reach (bit n for cascade n), recorded once per frame so
        // each cascade draws only its own casters without re-walking the
        // draws. A draw without bounds reaches every cascade.
        struct caster_range
        {
            std::size_t first{0};
            std::size_t count{0};
            uint32_t cascades{0};
        };

        // Configuration, fixed at construction (see rendering_engine::shadow_settings).
        uint32_t m_resolution{0};
        int m_cascade_count{1};
        float m_distance{0.0f};
        float m_bias{0.0f};
        uint32_t m_pcf_kernel{1};

        // The cascade depth array, one depth-only target per layer (each
        // importing its layer), and the comparison sampler the lit
        // shaders read the array through. The array is owned here (the
        // targets import it), so it is released after them.
        gpu::texture m_depth_texture{};
        std::array<gpu::render_target, max_shadow_cascades> m_targets{};
        gpu::sampler m_compare_sampler{};

        gpu::shader_module m_vertex_shader{};
        gpu::pipeline m_pipeline{};

        // The instanced twin of @ref m_pipeline for instanced casters;
        // shares the light layout and the fixed-function state.
        instanced_shadow_pipeline m_instanced{};
        // Built on the first alpha-tested caster (see shadow_casters.hpp).
        alpha_tested_shadow_pipeline m_alpha_tested{};
        // The coloured casters' pipelines into the transmittance map,
        // built on the first such caster.
        alpha_tested_shadow_pipeline m_colored{};

        // The transmittance map, one layer per cascade, and a colour
        // target over each layer; created on the first coloured caster.
        gpu::texture m_transmittance_texture{};
        std::array<gpu::render_target, max_shadow_cascades> m_transmittance_targets{};

        // The skinned twin of @ref m_pipeline for skinned casters.
        skinned_shadow_pipeline m_skinned{};

        // The light bind group (slot 0): a cascade's light-space
        // view-projection at binding 0, read from the device's upload
        // buffer at that cascade's offset in m_light_offsets. The model
        // matrix is each caster's draw record, read through the draw-data
        // group at slot 1.
        gpu::bind_group_layout m_light_layout{};
        // The draw-data group's layout (slot 1 of every caster pipeline).
        gpu::bind_group_layout m_draw_layout{};
        gpu::bind_group m_light_bind_group{};
        std::array<uint32_t, max_shadow_cascades> m_light_offsets{};

        // Reused across frames so the allocations persist. Collected
        // once per frame by prepare(), ahead of the cascades.
        std::vector<draw_item> m_items;
        std::vector<caster_range> m_casters;
        // This frame's coloured casters and the cascades each reaches (bit
        // n for cascade n), drawn into the transmittance map.
        std::vector<draw_item> m_colored_items;
        std::vector<uint32_t> m_colored_cascades;

        // The casters' world bounds, beside @ref m_items, the casters
        // reaching the cascade being planned, and the GPU culling they are
        // drawn through, one view per active cascade.
        std::vector<core::math::aabb> m_item_bounds;
        std::vector<uint8_t> m_item_bounded;
        // The draw each item came from, whose clusters the culling casts.
        std::vector<shadow_caster_clusters> m_item_clusters;
        std::vector<uint32_t> m_reaching;
        // The view being drawn's culling (its view state's), picked by
        // prepare(), and whether a view's culling runs on the GPU.
        shadow_culling* m_culling{nullptr};
        bool m_use_gpu_culling{false};

        // The marks of this frame's spatial-index query (scene_index::query),
        // indexed by proxy handle index.
        std::vector<uint8_t> m_marks;

        std::array<core::math::mat4, max_shadow_cascades> m_light_view_projections{};
        std::array<float, max_shadow_cascades> m_split_depths{};
        std::array<float, max_shadow_cascades> m_depth_biases{};
        int m_active_cascades{0};
        bool m_has_shadow{false};
        int m_shadow_light_index{-1};
        uint32_t m_culled{0};
        uint32_t m_caster_mask{layer_all};
    };
} // namespace rendering_engine
