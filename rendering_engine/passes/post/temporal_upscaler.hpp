// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#pragma once

#include <cstdint>

#include <core/math/vec2.hpp>
#include <rendering_engine/gpu/handle.hpp>
#include <rendering_engine/passes/frame_resources.hpp>
#include <rendering_engine/passes/pass.hpp>
#include <rendering_engine/passes/transient_pool.hpp>

namespace rendering_engine
{
    /**
     * @brief The scene's render extent along an axis of @p output texels at
     *        render scale @p scale: rounded to the nearest texel, at least
     *        one, and never more than @p output.
     */
    uint32_t scaled_extent(uint32_t output, float scale);

    /**
     * @brief The weight a temporal upscaler gives the current frame's sample
     *        for an output pixel, by @p distance, the distance in output
     *        pixels from the output pixel's centre to the point the sample
     *        saw (its render texel's centre moved back by the jitter).
     *
     * A Gaussian of about one output pixel: 1 for a sample on the pixel's
     * centre, about 0.1 a pixel away. At render scale 1 the sample is never
     * more than half a pixel off, so the current frame always counts; below
     * it, an output pixel no sample fell near this frame leans on the
     * history and fills in over the jitter sequence. Mirrored by
     * shaders/passes/taa_resolve.hlsl.
     */
    float upsample_weight(const core::math::vec2& distance);

    /**
     * @brief The point, in the render target's UV space, the sample of the
     *        render texel @p texel saw, rendered @p render_width x
     *        @p render_height with the NDC jitter @p jitter: the texel's
     *        centre moved back by the jitter.
     */
    core::math::vec2 jittered_sample_uv(const core::math::vec2& texel,
                                        uint32_t render_width,
                                        uint32_t render_height,
                                        const core::math::vec2& jitter);

    /**
     * @brief What a temporal upscaler works from in one frame.
     *
     * The inputs every temporal upscaler takes (FSR, DLSS and XeSS ask for
     * the same): the jittered HDR scene colour at the render resolution, its
     * depth and motion vectors (UV-space, current minus previous, at the
     * render resolution), the jitter, the exposure, and the two resolutions.
     */
    struct upscaler_frame
    {
        // The scene colour, its depth and the motion vectors, at the render
        // resolution.
        gpu::texture color{};
        gpu::texture depth{};
        gpu::texture velocity{};

        // The eye adaptation's 1x1 result (frame_resources::exposure: r the
        // adapted EV100, g log2 of the exposure), when auto exposure keeps
        // one; it is the previous frame's, since auto exposure meters the
        // upscaled image after this pass, and is looked up at record time,
        // so it is set in record_upscale() only. Invalid otherwise, with
        // @ref exposure_scale the manual exposure.
        gpu::texture exposure{};
        float exposure_scale{1.0f};

        // This frame's projection jitter, in NDC units of the render
        // target (frame_context::jitter).
        core::math::vec2 jitter{0.0f, 0.0f};

        uint32_t render_width{0};
        uint32_t render_height{0};
        uint32_t output_width{0};
        uint32_t output_height{0};

        // Whether the upscaler must drop what it accumulated: the first
        // frame, a frame with no camera or a different camera, a camera
        // cut, a resize, or the first frame after the pass did not run.
        bool reset{true};

        // The frame being drawn, for what an implementation reads beyond the
        // above (its own settings in post, the camera).
        const frame_context* context{nullptr};
    };

    /**
     * @brief The temporal upscaler pass interface: resolves the jittered
     *        scene at the render resolution into a stable image at the output
     *        resolution.
     *
     * The pass sits in the list as @ref builtin_passes::taa, right after the
     * velocity pass and the volumetric fog and ahead of motion blur, bloom,
     * auto exposure and tonemap, which all run at the output resolution on
     * what it produces. This base declares and wires the contract every
     * implementation shares: it reads the scene colour, depth and motion
     * vectors, creates the output (a new version of
     * @ref frame_resources::scene_color, a transient at the output
     * resolution, @ref transient_texture_desc::output), publishes it, and
     * decides when the accumulated state must be dropped
     * (@ref upscaler_frame::reset). An implementation fills in the work:
     * @ref prepare_upscale and @ref record_upscale, and the history it keeps
     * in @ref declare_history.
     *
     * The renderer renders every view of a frame through the same pass:
     * the base keeps its output transient and what the reset compares
     * against per view, and an implementation keeps its history per view
     * too, in a @ref pass_view_state of its own reached through
     * @c frame.context->view_state (see @ref frame_context::view_state),
     * so two views never blend into each other's history.
     *
     * The built-in temporal AA (@ref taa_pass) is the default
     * implementation; another one (FSR, DLSS, XeSS) derives from this class
     * and replaces it through @c renderer::set_temporal_upscaler. The
     * renderer enables the pass while temporal AA runs
     * (@c post_settings::taa.enabled); while it is off the scene colour
     * reaches the post chain at the render resolution and tonemap stretches
     * it.
     *
     * Reads the scene depth in the view's convention: reversed, near 1 and
     * far 0 (view_depth.hpp).
     */
    struct temporal_upscaler : pass
    {
        ~temporal_upscaler() override;

        temporal_upscaler(const temporal_upscaler&) = delete;
        temporal_upscaler& operator=(const temporal_upscaler&) = delete;

        const char* name() const final
        {
            return builtin_passes::taa;
        }

        void declare_io(pass_io_builder& io) const final;

        // Gathers the frame's inputs, decides the reset, follows the output
        // transient and publishes it, then hands over to prepare_upscale().
        void prepare(const frame_context& ctx) final;

        // Completes the frame's inputs with the exposure and hands over to
        // record_upscale().
        void record(gpu::command_encoder& encoder, const frame_context& ctx) final;

        /**
         * @brief The projection jitter, in NDC units of the render target, a view renders frame @p frame_index
         *        with when its scene is rendered @p render_width x @p render_height and upscaled to
         *        @p output_width across; the renderer publishes it as @c frame_context::jitter.
         *
         * The engine's temporal AA sequence (@ref taa_jitter_ndc) by default; an implementation whose
         * accumulation is tuned to a sequence of its own returns that one, and one that draws nothing for a view
         * of these sizes returns none, since nothing resolves that view's jittered scene.
         */
        virtual core::math::vec2 projection_jitter(uint64_t frame_index,
                                                   uint32_t render_width,
                                                   uint32_t render_height,
                                                   uint32_t output_width) const;

    protected:
        // @p device is the one the implementation creates its resources
        // on; it outlives the pass.
        explicit temporal_upscaler(gpu::device& device);

        gpu::device& device() const noexcept
        {
            return *m_device;
        }

        // Declares what the implementation keeps from frame to frame (a
        // history it reads unordered and writes), beside the contract's
        // declarations.
        virtual void declare_history(pass_io_builder& io) const;

        // Builds the frame's work into @p output, a target at the output
        // resolution over the transient the passes after this one read as
        // the scene colour. False when the implementation draws nothing this
        // frame: the base then publishes nothing, and the scene colour flows
        // on as it was.
        virtual bool prepare_upscale(const upscaler_frame& frame, const transient_target& output) = 0;

        // Records the frame's work, as prepare_upscale() built it.
        virtual void record_upscale(gpu::command_encoder& encoder, const upscaler_frame& frame) = 0;

    private:
        struct view_state;

        gpu::device* m_device{nullptr};

        // This view's inputs and whether it draws, decided by prepare().
        upscaler_frame m_frame{};
        bool m_draw{false};
    };
} // namespace rendering_engine
