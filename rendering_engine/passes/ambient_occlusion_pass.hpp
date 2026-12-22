// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#pragma once

#include <cstdint>

#include <rendering_engine/gpu/handle.hpp>
#include <rendering_engine/passes/frame_resources.hpp>
#include <rendering_engine/passes/pass.hpp>

namespace rendering_engine
{
    /**
     * @brief Ground-truth ambient occlusion (GTAO): how much of the
     *        hemisphere above each pixel the scene around it hides, which the
     *        lit materials darken their ambient and image-based light by.
     *
     * Runs in the scene stage, after the depth pre-pass and before the scene
     * pass, so the scene is shaded with the occlusion of its own frame; the
     * renderer runs the pre-pass on every frame of a view this pass is
     * active for. Three compute stages, each a dispatch of 8x8 workgroups:
     *
     *  1. Search (half resolution, @c passes/gtao.hlsl): reconstructs each
     *     texel's view-space position and normal from the scene depth, then
     *     searches the depth for the horizons of a few slices
     *     (@ref ambient_occlusion_sampling_for) and integrates their
     *     visibility (@ref gtao_slice_visibility). The slices' rotation and
     *     the steps' offset come from a per-pixel noise that moves each
     *     frame while temporal AA runs.
     *  2. Temporal (half resolution, @c passes/gtao_temporal.hlsl):
     *     reprojects each texel into the view's history through the camera's
     *     motion and blends it in when it saw the same surface
     *     (@ref ambient_occlusion_current_weight). The history is kept per
     *     view, two textures written in turn, and restarts on the frames the
     *     temporal-AA history does: the first frame, a camera cut or another
     *     camera, a resize, a frame the pass did not run, and every frame
     *     while temporal AA is off, when the noise stands still.
     *  3. Upsample (full resolution, @c passes/gtao_upsample.hlsl): a
     *     bilateral gather of the accumulated texels around each pixel,
     *     weighted by distance and by how closely their depth matches the
     *     pixel's, raised to the intensity (@ref ambient_occlusion_shade).
     *
     * The result, published as @ref frame_resources::ambient_occlusion,
     * holds each pixel's visibility and the view depth it was computed at;
     * the scene pass binds it in its per-frame group, and the lit materials
     * (@c shaders/include/ambient_occlusion.hlsli) darken the ambient term
     * of a fragment at that depth only, so a transparent surface in front
     * keeps its light.
     *
     * The settings are the view's @ref frame_context::post ambient
     * occlusion. The pass dispatches nothing, and publishes nothing, while
     * they are inactive (the default), without a camera, without the depth
     * pre-pass's depth or on a device without compute; the lit materials
     * then see full visibility. Its GPU time is the profiler's timing of
     * the pass (@c --stats-out's @c gpu_passes_ms).
     *
     * Reads the scene depth in the view's convention: reversed, near 1 and
     * far 0 (view_depth.hpp).
     */
    struct ambient_occlusion_pass : pass
    {
        explicit ambient_occlusion_pass(gpu::device& device);
        ~ambient_occlusion_pass() override;

        ambient_occlusion_pass(const ambient_occlusion_pass&) = delete;
        ambient_occlusion_pass& operator=(const ambient_occlusion_pass&) = delete;

        // Decides whether the view's frame runs, follows the view's targets
        // and the scene depth, uploads the parameters and publishes the
        // result.
        void prepare(const frame_context& ctx) override;

        void record(gpu::command_encoder& encoder, const frame_context& ctx) override;

        const char* name() const override
        {
            return builtin_passes::ambient_occlusion;
        }

        void declare_io(pass_io_builder& io) const override
        {
            // The depth the pre-pass laid down, which every stage reads.
            io.read(frame_resources::scene_depth, gpu::resource_state::shader_read);
            io.read_optional(frame_resources::depth_prepass);
            io.write(frame_resources::ambient_occlusion, gpu::resource_state::storage);
        }

    private:
        struct view_state;

        // Packs and uploads this frame's parameters block, keeping its
        // offset in @ref m_params_offset.
        void upload_params(const frame_context& ctx, uint32_t full_height, bool history_valid);

        gpu::device* m_device{nullptr};

        gpu::shader_module m_search_shader{};
        gpu::shader_module m_temporal_shader{};
        gpu::shader_module m_upsample_shader{};
        gpu::bind_group_layout m_search_layout{};
        gpu::bind_group_layout m_temporal_layout{};
        gpu::bind_group_layout m_upsample_layout{};
        gpu::pipeline m_search_pipeline{};
        gpu::pipeline m_temporal_pipeline{};
        gpu::pipeline m_upsample_pipeline{};

        // False on a device without compute or when a pipeline failed:
        // the pass then never runs.
        bool m_supported{false};

        // What this view's record() dispatches, decided by prepare().
        bool m_runs{false};
        uint32_t m_params_offset{0};
        gpu::bind_group m_search_group{};
        gpu::bind_group m_temporal_group{};
        gpu::bind_group m_upsample_group{};
        uint32_t m_half_width{0};
        uint32_t m_half_height{0};
        uint32_t m_full_width{0};
        uint32_t m_full_height{0};
    };
} // namespace rendering_engine
