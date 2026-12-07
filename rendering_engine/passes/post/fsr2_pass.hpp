// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#pragma once

#include <array>
#include <cstdint>

#include <core/math/vec2.hpp>
#include <rendering_engine/gpu/handle.hpp>
#include <rendering_engine/passes/post/temporal_upscaler.hpp>

namespace rendering_engine
{
    /**
     * @brief The projection jitter, in NDC units of the render target, a view renders frame @p frame_index with
     *        under FSR 2 when its scene is rendered @p render_width x @p render_height and upscaled to
     *        @p output_width across: FSR 2's sequence (@ref fsr2_jitter_ndc) for a render size FSR 2 runs at
     *        (@ref fsr2_render_size_supported), and none for one it does not, whose scene flows on unresolved.
     */
    core::math::vec2
    fsr2_view_jitter(uint64_t frame_index, uint32_t render_width, uint32_t render_height, uint32_t output_width);

    /**
     * @brief AMD FidelityFX Super Resolution 2.2 as the temporal upscaler (see @ref temporal_upscaler for where it
     *        runs and what it reads and produces).
     *
     * FSR 2's own kernels (shaders/passes/fsr2_*.hlsl over the vendored FidelityFX headers, include/fsr2.hlsli)
     * run as five compute dispatches a frame, in FidelityFX's order: the luminance pyramid (a single-pass
     * downsample of the scene's luminance, with FSR 2's auto exposure) at the render resolution, the
     * reconstruction of the previous frame's depth with the dilated motion vectors and depth, the depth clip
     * (disocclusion and the prepared colour), the locks on thin features, and the accumulation, which reprojects
     * and rectifies the history and blends the current frame into it at the output resolution. A fullscreen draw
     * then copies the history's colour, the upscaled image, into the output the base hands on. What the kernels
     * are given each frame is worked out by fsr2_constants.hpp, as FidelityFX's runtime would.
     *
     * The scene renders with FSR 2's jitter sequence (@ref projection_jitter, @ref fsr2_jitter_ndc), whose
     * length follows the upscale ratio. The exposure FSR 2 compares and blends under is the engine's eye
     * adaptation while auto exposure is on and has metered a frame, and FSR 2's own auto exposure otherwise.
     * FSR 2 is given the reactive mask the reactive mask pass draws (@ref frame_resources::reactive_mask, in
     * FidelityFX's convention; an empty one while none is published) and no transparency and composition mask,
     * and its sharpening (RCAS) does not run.
     *
     * Every view keeps its own resources (the history at the output resolution, the intermediate images at the
     * render resolution), created the first frame the view upscales and again when either size changes, which
     * restarts the history. A render size FSR 2 cannot run at (@ref fsr2_render_size_supported) draws nothing:
     * the scene renders without jitter (@ref fsr2_view_jitter) and its colour flows on at the render resolution.
     *
     * FSR 2 needs compute, image atomics and storage images it can read back in several formats
     * (@c fsr2_format_needs); the renderer creates this pass only on a device that offers them and runs the
     * engine's temporal AA otherwise.
     */
    struct fsr2_pass final : temporal_upscaler
    {
        /**
         * @brief Creates the kernels' and the copy's pipelines on @p device. A zero @p width or @p height (a
         *        degenerate drawable) leaves the pass disabled: it draws nothing and the scene colour flows on.
         * @throws std::runtime_error when a kernel does not compile or a pipeline cannot be created.
         */
        fsr2_pass(gpu::device& device, uint32_t width, uint32_t height);
        ~fsr2_pass() override;

        fsr2_pass(const fsr2_pass&) = delete;
        fsr2_pass& operator=(const fsr2_pass&) = delete;

        /** @brief FSR 2's jitter (@ref fsr2_view_jitter), and none while the pass is disabled. */
        core::math::vec2 projection_jitter(uint64_t frame_index,
                                           uint32_t render_width,
                                           uint32_t render_height,
                                           uint32_t output_width) const override;

    private:
        void declare_history(pass_io_builder& io) const override;
        bool prepare_upscale(const upscaler_frame& frame, const transient_target& output) override;
        void record_upscale(gpu::command_encoder& encoder, const upscaler_frame& frame) override;

        struct view_state;

        /** @brief One kernel: its module, its bind-group layout and its pipeline. */
        struct kernel
        {
            gpu::shader_module shader{};
            gpu::bind_group_layout layout{};
            gpu::pipeline pipeline{};
        };

        // Rebuilds @p state's bind groups over its resources and this
        // frame's inputs, remembering the inputs.
        void rebuild_bind_groups(view_state& state,
                                 gpu::texture color,
                                 gpu::texture depth,
                                 gpu::texture velocity,
                                 gpu::texture exposure,
                                 gpu::texture reactive_mask);

        // Destroys the pipelines and what they are built from.
        void release();

        kernel m_luminance_pyramid{};
        kernel m_reconstruct{};
        kernel m_depth_clip{};
        kernel m_lock{};
        kernel m_accumulate{};

        // The copy of the upscaled image into the output.
        gpu::shader_module m_vertex_shader{};
        gpu::shader_module m_output_shader{};
        gpu::bind_group_layout m_output_layout{};
        gpu::pipeline m_output_pipeline{};
        gpu::buffer m_vertex_buffer{};

        // One texel of 0, which the depth clip reads as the reactive mask
        // while no pass publishes one.
        gpu::texture m_no_reactive_mask{};

        // What prepare_upscale() worked out for record_upscale(): the view
        // being upscaled, the half of its ping-pong pairs this frame
        // writes, the constant blocks in the device's upload buffer, the
        // luminance pyramid's work groups and the output's target.
        view_state* m_view{nullptr};
        uint32_t m_write_index{0};
        uint32_t m_constants_offset{0};
        uint32_t m_spd_constants_offset{0};
        std::array<uint32_t, 2> m_spd_groups{};
        gpu::render_target m_output_target{};

        // False when the drawable was degenerate at construction.
        bool m_enabled{false};
    };
} // namespace rendering_engine
