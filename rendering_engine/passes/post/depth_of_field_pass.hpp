// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include <rendering_engine/gpu/handle.hpp>
#include <rendering_engine/passes/frame_resources.hpp>
#include <rendering_engine/passes/pass.hpp>
#include <rendering_engine/passes/transient_pool.hpp>

namespace rendering_engine
{
    /**
     * @brief Depth of field: blurs what lies off the active camera's focus
     *        by the circle of confusion its lens gives each depth
     *        (@c lens_settings, @c depth_of_field.hpp), in the shape of the
     *        lens's aperture.
     *
     * It runs in the post stage after the temporal upscaler and before
     * motion blur and bloom, on the HDR image at the output resolution. The
     * upscaler then resolves a sharp, jittered image whose depth and motion
     * vectors match its colour; a blur before it would smear a foreground
     * object over a background whose vectors still say where the background
     * moves, which the reprojection cannot follow. After it, one placement
     * serves temporal AA, FSR 2 and any upscaler a game installs, at any
     * render scale, and the blur's radius is a fraction of the image the
     * player sees. Motion blur and bloom then work on the defocused image,
     * as a camera's shutter and lens glare would.
     *
     * Eight fullscreen-triangle draws, each a fragment stage every backend
     * runs alike:
     *
     *  1. Setup (half resolution): each texel averages the 2x2 block of the
     *     image it stands for and stores its signed circle of confusion
     *     (negative in front of the focus), computed from the nearest of the
     *     scene depths under it, so a foreground edge keeps its blur from one
     *     jittered frame to the next.
     *  2. Tiles (an eighth of the resolution): the widest near-field blur of
     *     each 4x4 block of half-resolution texels.
     *  3. Dilate, horizontally then vertically: each tile takes the widest
     *     blur of the tiles around it whose blur reaches it, so the near
     *     field's gather knows how far an out-of-focus foreground spills
     *     past its silhouette.
     *  4. Far field (half resolution): a gather through the bokeh kernel
     *     (@c bokeh_kernel) scaled by the texel's own blur, each tap counted
     *     only where its own blur covers the texel and it lies behind the
     *     focus, so nothing in focus or in front of it bleeds into the
     *     blurred background (no halo around a sharp object).
     *  5. Near field (half resolution): a gather through the same kernel
     *     scaled by the tile's dilated blur, each tap weighted by whether its
     *     blur reaches the texel and by its area, giving the foreground's
     *     colour premultiplied by how much of the texel it covers.
     *  6. Postfilter: a 3x3 tent over the far field, among far-field texels
     *     only, that fills the gaps between the kernel's taps; written back
     *     into the setup transient.
     *  7. Composite (output resolution): blends into the scene colour, in
     *     place, the far field upsampled among far-field texels (a sharp
     *     pixel never takes the blurred background's colour) and the near
     *     field over it, by the pixel's own circle of confusion; a pixel in
     *     focus with no foreground over it is left as it was.
     *
     * The kernel is the same every frame: the effect is stable on its own,
     * since nothing after it accumulates frames to average a varying
     * pattern away. Its cost is one setup tap of the colour and four of the
     * depth per half-resolution texel, 16 per tile, twice the tile reach per
     * dilated tile, the kernel's taps (25, 49 or 81 by
     * @ref depth_of_field_settings::quality) per half-resolution texel for
     * each field, 9 for the postfilter, and 9 depth, 4 far-field and 4
     * near-field taps per output pixel for the composite.
     *
     * Always in the pass list, but @ref record draws nothing unless
     * @ref frame_context::post enables it and the active camera's lens asks
     * for it through a perspective projection (@c depth_of_field_active), so
     * with the default settings the frame is unchanged. A degenerate
     * backbuffer leaves the pass disabled.
     *
     * Reads the scene depth in the view's convention: reversed, near 1 and
     * far 0 (view_depth.hpp).
     */
    struct depth_of_field_pass : pass
    {
        // A zero @p width or @p height (a degenerate drawable) leaves the
        // pass disabled; the targets are each view's transients, and the
        // scene colour and depth are looked up every frame, the bind
        // groups sampling them rebuilt whenever a handle changes.
        depth_of_field_pass(gpu::device& device, uint32_t width, uint32_t height);
        ~depth_of_field_pass() override;

        depth_of_field_pass(const depth_of_field_pass&) = delete;
        depth_of_field_pass& operator=(const depth_of_field_pass&) = delete;

        // Decides whether the frame draws, uploads the params block and
        // rebinds the view's inputs when a handle changed.
        void prepare(const frame_context& ctx) override;

        void record(gpu::command_encoder& encoder, const frame_context& ctx) override;

        const char* name() const override
        {
            return builtin_passes::depth_of_field;
        }

        void declare_io(pass_io_builder& io) const override
        {
            // The setup samples the scene colour and every stage that needs
            // a circle of confusion the scene depth; the composite blends
            // into the scene colour, in place.
            io.read(frame_resources::scene_depth, gpu::resource_state::shader_read);
            io.read(frame_resources::scene_color, gpu::resource_state::shader_read);
            io.write(frame_resources::scene_color);
            // The half-resolution fields and the tiles of the near field's
            // reach, at the output resolution's half and eighth, rounded up
            // so every pixel has its texel: rgba16f, which only this pass
            // uses.
            io.create(setup_transient, {gpu::texture_format::rgba16_float, 1, true, true});
            io.create(far_transient, {gpu::texture_format::rgba16_float, 1, true, true});
            io.create(near_transient, {gpu::texture_format::rgba16_float, 1, true, true});
            io.create(tiles_transient, {gpu::texture_format::rgba16_float, 3, true, true});
            io.create(dilate_transient, {gpu::texture_format::rgba16_float, 3, true, true});
        }

        // The names of the pass's transients.
        static constexpr const char* setup_transient = "depth_of_field_setup";
        static constexpr const char* far_transient = "depth_of_field_far";
        static constexpr const char* near_transient = "depth_of_field_near";
        static constexpr const char* tiles_transient = "depth_of_field_tiles";
        static constexpr const char* dilate_transient = "depth_of_field_dilate";

        /// The draws the pass records, in order.
        static constexpr std::size_t stage_count = 8;

    private:
        // The device this pass creates its resources on and releases them
        // through; handed in by the renderer and outlives the pass.
        gpu::device* m_device{nullptr};

        struct view_state;

        // Builds @p state's bind groups, one per stage, against
        // @p scene_color, @p scene_depth and its transients, remembering
        // the handles.
        void rebuild_bind_groups(view_state& state, gpu::texture scene_color, gpu::texture scene_depth);

        gpu::shader_module m_vertex_shader{};
        std::array<gpu::shader_module, stage_count> m_fragment_shaders{};
        gpu::buffer m_vertex_buffer{};

        // One layout for every stage: {texture @0, texture @1, texture @2,
        // params @3 by dynamic offset}; a stage that samples fewer textures
        // binds the scene depth in the slots it leaves unread.
        gpu::bind_group_layout m_layout{};
        std::array<gpu::pipeline, stage_count> m_pipelines{};

        // This frame's params block in the device's upload buffer, which
        // every stage reads.
        uint32_t m_params_offset{0};

        // What this view's record() draws with, picked by prepare(): each
        // stage's target and bind group.
        std::array<gpu::render_target, stage_count> m_targets{};
        std::array<gpu::bind_group, stage_count> m_groups{};

        // False when the backbuffer dimensions are degenerate; record()
        // then no-ops.
        bool m_enabled{false};

        // Whether this frame's record() draws, decided by prepare().
        bool m_draws{false};
    };
} // namespace rendering_engine
