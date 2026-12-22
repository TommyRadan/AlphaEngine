// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#pragma once

#include <array>
#include <cstdint>
#include <vector>

#include <rendering_engine/gpu/handle.hpp>
#include <rendering_engine/passes/frame_resources.hpp>
#include <rendering_engine/passes/pass.hpp>
#include <rendering_engine/passes/transient_pool.hpp>
#include <rendering_engine/volumes/packed_volumes.hpp>

namespace rendering_engine
{
    /**
     * @brief Raymarched volumetric fog: lit haze and light shafts
     *        composited over the HDR scene colour before bloom and
     *        tonemap.
     *
     * The distance and height fog the lit materials apply are analytic
     * per-fragment terms: they cannot show light scattering through the
     * air, occluders cutting shafts out of it, or fog glowing around a
     * point or spot light. This pass marches the height-fog medium per
     * pixel instead, in three fullscreen-triangle stages:
     *
     *  1. March (half resolution): reconstructs the pixel's world position
     *     from the scene depth and the jittered inverse view-projection it
     *     was rasterised with, then steps from the camera toward it (capped
     *     at @ref volumetric_fog_settings::max_distance), accumulating the
     *     transmittance and the light the medium scatters toward the
     *     camera: ambient, every directional light through a
     *     Henyey-Greenstein phase and a tap of the cascaded shadow map, and
     *     the first few point and spot lights with the lit materials'
     *     attenuation and a tap of their shadow maps. The start of every
     *     ray is jittered by interleaved gradient noise, varied per frame
     *     while temporal AA is on so the resolve averages the banding away.
     *  2. Upsample (full resolution): a depth-aware (joint bilateral)
     *     upsample of the march into a full-resolution target, so fog does
     *     not bleed across silhouettes.
     *  3. Composite: blends the upsampled fog into the scene-colour target
     *     as scene * transmittance + in-scattered light (blend factors one
     *     / src_alpha, rgb only).
     *
     * The composite blends rather than sampling the scene colour, so it
     * needs no ping-pong copy.
     *
     * The march binds the scene pass's per-frame group at slot 0 (the
     * @ref view_globals block, the lights and the shadow blocks and maps),
     * looked up in the published @ref frame_resources::scene_view the way
     * the debug pass takes it, plus its own parameters and the scene depth
     * at slot 1. The medium is the
     * scene's height fog (@ref fog_settings::height_density, falloff and
     * reference height) times @ref volumetric_fog_settings::density_scale;
     * while it runs the lit materials start their analytic height fog at
     * the march's max distance (see @ref volumetric_fog_active), so the
     * two never attenuate the same stretch twice. It covers the stretch
     * nearest the camera, so it goes last, over a scene colour that already
     * carries the atmosphere's air and the rest of the height fog; the order
     * is in the documentation of @c lighting/atmosphere.hpp.
     *
     * Beside it the march crosses the view's sparse volumes
     * (@c volumes/volume.hpp): the renderer publishes the drawn volumes and
     * the buffer of their grids (@ref frame_resources::volumes), and
     * @ref prepare packs the records of those the view sees
     * (@ref pack_view_volumes) into a buffer the view keeps, bound at slot 1
     * with the grids; and the nearest grid fluid in view
     * (@ref frame_resources::fluids, @ref append_view_fluid) is one more
     * record, read from its texture of density and heat. A volume is marched
     * whatever the volumetric settings say, through at least
     * @ref volumetric_fog_settings::volume_steps steps.
     *
     * Always in the pass list, but @ref record draws nothing unless a
     * camera is active and there is a medium: the height fog, while
     * @ref frame_context::post enables it and it has a density, or a volume
     * in view; so with the default settings and no volume the frame is
     * unchanged. A degenerate backbuffer leaves the pass disabled.
     *
     * Reads the scene depth in the view's convention: reversed, near 1 and
     * far 0 (view_depth.hpp).
     */
    struct volumetric_fog_pass : pass
    {
        // @p frame_layout is the scene pass's per-frame layout, which the
        // march pipeline reserves slot 0 for. A zero @p width or
        // @p height (a degenerate drawable) leaves the pass disabled; the
        // targets are each view's transients. The group bound there is not a
        // constructor input: the march binds the scene pass's jittered
        // per-frame group (the view the scene depth was rasterised with),
        // looked up in @ref frame_resources::scene_view each frame after
        // the scene pass refilled its buffers, so it always reflects the
        // current view, lights and shadow casters. Nor is the scene depth:
        // it is looked up every frame (@ref frame_resources::scene_depth),
        // and the bind groups sampling it are rebuilt whenever that handle
        // changes.
        volumetric_fog_pass(gpu::device& device, gpu::bind_group_layout frame_layout, uint32_t width, uint32_t height);
        ~volumetric_fog_pass() override;

        volumetric_fog_pass(const volumetric_fog_pass&) = delete;
        volumetric_fog_pass& operator=(const volumetric_fog_pass&) = delete;

        // Decides whether the frame marches, writes the params block and
        // rebinds the scene depth when its handle changed.
        void prepare(const frame_context& ctx) override;

        void record(gpu::command_encoder& encoder, const frame_context& ctx) override;

        const char* name() const override
        {
            return builtin_passes::volumetric_fog;
        }

        void declare_io(pass_io_builder& io) const override
        {
            // The march samples the scene depth and, through the scene
            // pass's per-frame group, the three shadow maps; the composite
            // blends over the scene colour, reading it through the blend.
            io.read(frame_resources::scene_depth, gpu::resource_state::shader_read);
            io.read_optional(frame_resources::scene_view);
            io.read_optional(frame_resources::directional_shadow);
            io.read_optional(frame_resources::local_shadows);
            io.read_optional(frame_resources::volumes);
            io.read_optional(frame_resources::fluids);
            io.read(frame_resources::scene_color);
            io.write(frame_resources::scene_color, gpu::resource_state::render_target);
            // The march at half resolution, rounded up so every
            // full-resolution pixel has the texel of its 2x2 block, and the
            // full-resolution upsample, both rgba16f, which only this pass
            // uses.
            io.create(march_transient, {gpu::texture_format::rgba16_float, 1, true});
            io.create(upsample_transient, {gpu::texture_format::rgba16_float, 0, false});
        }

        // The names of the pass's transients.
        static constexpr const char* march_transient = "volumetric_fog_march";
        static constexpr const char* upsample_transient = "volumetric_fog_upsample";

    private:
        // The device this pass creates its resources on and releases them
        // through; handed in by the renderer and outlives the pass.
        gpu::device* m_device{nullptr};

        struct view_state;

        // Packs this frame's params block (the volumetric settings, the
        // noise frame and the camera's inverse projection) and uploads it,
        // keeping its offset in @ref m_params_offset. prepare() calls it
        // once per drawn frame, before the stages that read it are
        // recorded.
        void upload_params(const frame_context& ctx, bool height_fog, uint32_t volume_count);

        // Builds @p state's march, upsample and composite bind groups
        // against @p scene_depth, its transients, its volume records and
        // @p grids and @p fluid, remembering the handles.
        void rebuild_bind_groups(view_state& state, gpu::texture scene_depth, gpu::buffer grids, gpu::texture fluid);

        gpu::shader_module m_vertex_shader{};
        gpu::shader_module m_march_shader{};
        gpu::shader_module m_upsample_shader{};
        gpu::shader_module m_composite_shader{};
        gpu::buffer m_vertex_buffer{};
        // What the march binds for the volumes' grids while the view has none.
        gpu::buffer m_no_volume_grids{};
        // What the march binds for a fluid's density and heat while the view has none.
        gpu::texture m_no_fluid{};
        // The records of the volumes this view marches, packed by prepare().
        std::vector<gpu_volume> m_volume_records;

        // This frame's params block in the device's upload buffer, which
        // the march and the upsample share; uploaded every drawn frame by
        // @ref upload_params.
        uint32_t m_params_offset{0};

        // March slot 1: {params @ volumetric_fog_params, scene depth @
        // volumetric_fog_depth, volume records @ volumetric_fog_volumes,
        // volume grids @ volumetric_fog_volume_grids, fluid @
        // volumetric_fog_fluid}, numbered from the shader binding table
        // because slot 0 is the scene's per-frame set. The upsample and
        // composite bind nothing of the scene's and number locally:
        // {march @0, scene depth @1, params @2} and {upsampled fog @0}.
        gpu::bind_group_layout m_march_layout{};
        gpu::bind_group_layout m_upsample_layout{};
        gpu::bind_group_layout m_composite_layout{};

        gpu::pipeline m_march_pipeline{};
        gpu::pipeline m_upsample_pipeline{};
        gpu::pipeline m_composite_pipeline{};

        // What this view's record() draws with, picked by prepare() from
        // what the view keeps (its view_state): the targets over the view's
        // march and upsample transients and the three bind groups.
        gpu::render_target m_march_target{};
        gpu::render_target m_upsample_target{};
        gpu::bind_group m_march_bind_group{};
        gpu::bind_group m_upsample_bind_group{};
        gpu::bind_group m_composite_bind_group{};

        // The scene pass's jittered per-frame group the march binds at
        // slot 0 and the scene colour target the composite blends into,
        // looked up by prepare() on a drawn frame.
        gpu::bind_group m_frame_group{};
        // The offsets that bind m_frame_group to this frame's blocks.
        std::array<uint32_t, scene_frame_block_count> m_frame_offsets{};
        gpu::render_target m_target{};

        // False when the backbuffer dimensions are degenerate (no
        // settings, zero-sized window); record() then no-ops.
        bool m_enabled{false};

        // Whether this frame's record() draws, decided by prepare().
        bool m_draws{false};
    };
} // namespace rendering_engine
