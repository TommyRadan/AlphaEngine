// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#pragma once

#include <array>
#include <cstdint>

#include <rendering_engine/gpu/handle.hpp>
#include <rendering_engine/passes/post/temporal_upscaler.hpp>

namespace rendering_engine
{
    /**
     * @brief One view's temporal-AA history: the accumulated image of the
     *        frames the view's camera rendered, at the output resolution, as
     *        a ping-pong pair of @c rgba16f textures.
     *
     * The resolve writes one half while sampling the other (the previous
     * frame's resolve), and the roles swap every frame, so no copy is
     * needed. There is one per view; the renderer draws one view today.
     */
    struct taa_view_history
    {
        std::array<gpu::texture, 2> textures{};
        uint32_t width{0};
        uint32_t height{0};

        // The half the next resolve writes; the other holds the history.
        uint32_t write_index{0};
    };

    /**
     * @brief The built-in temporal upscaler: temporal anti-aliasing on the
     *        HDR scene colour, resolving the render resolution to the output
     *        resolution (see @ref temporal_upscaler for where it runs and
     *        what it reads and produces).
     *
     * Where FXAA smooths one frame spatially, TAA accumulates many
     * sub-pixel-jittered frames into one stable, supersampled image: the
     * scene pass jitters the projection by the Halton(2,3) offset the
     * renderer publishes in @ref frame_context::jitter each frame, so every
     * frame samples the scene at a slightly different sub-pixel position,
     * and this pass blends those frames over time. Below render scale 1
     * the same accumulation fills in the output pixels the render
     * resolution does not reach, each frame's sample weighted by how close
     * it fell to the output pixel (@ref upsample_weight).
     *
     * The resolve (shaders/passes/taa_resolve.frag.glsl, its maths in
     * @c taa_resolve_math.hpp and @c temporal_upscaler.hpp) dilates the
     * motion vectors to the closest depth of each pixel's 3x3 neighbourhood
     * (of render texels), fetches the reprojected history through a
     * Catmull-Rom filter, clips it into the neighbourhood's YCoCg variance
     * box and blends it with the current frame with luma-divided weights.
     * It writes the history and, in the same draw, the upscaled scene
     * colour the base hands on: bloom composites into the scene colour in
     * place, which must not reach the history.
     *
     * The history is the pass's own (@ref taa_view_history), declared to the
     * frame graph as the unordered @c "taa_history" it reads and writes, and
     * restarts from the current image alone whenever the base says so
     * (@ref upscaler_frame::reset). FXAA is the alternative to it, not a pass
     * after it.
     */
    struct taa_pass final : temporal_upscaler
    {
        // @p width / @p height are the output dimensions the history is sized
        // against.
        taa_pass(gpu::device& device, uint32_t width, uint32_t height);
        ~taa_pass() override;

        taa_pass(const taa_pass&) = delete;
        taa_pass& operator=(const taa_pass&) = delete;

        // Recreates the history at the new output size.
        void resize(uint32_t width, uint32_t height) override;

    private:
        void declare_history(pass_io_builder& io) const override;
        bool prepare_upscale(const upscaler_frame& frame, const transient_target& output) override;
        void record_upscale(gpu::command_encoder& encoder, const upscaler_frame& frame) override;

        // (Re)creates @p history's two textures at @p width x @p height.
        void create_history(taa_view_history& history, uint32_t width, uint32_t height);
        void destroy_history(taa_view_history& history);

        // Rebuilds, for each history half, the two-attachment target the
        // resolve writes (that half, then the output transient @p output).
        void rebuild_targets(const transient_target& output);
        void destroy_targets();

        // Rebuilds, for each half, the resolve bind group that writes it
        // while sampling the other half as history, against this frame's
        // inputs, remembering them.
        void rebuild_bind_groups(gpu::texture current_color, gpu::texture velocity, gpu::texture depth);
        void destroy_bind_groups();

        gpu::shader_module m_vertex_shader{};
        gpu::shader_module m_resolve_shader{};

        gpu::buffer m_vertex_buffer{};
        // This frame's resolve params block in the device's upload buffer.
        uint32_t m_params_offset{0};

        // {currentColor @0, historyColor @1, velocity @2, sceneDepth @3,
        // params @4}.
        gpu::bind_group_layout m_resolve_layout{};
        gpu::pipeline m_resolve_pipeline{};

        // The one view's history.
        taa_view_history m_history{};

        // The two-attachment targets and bind groups per history half, and
        // the output texture the targets were built over.
        std::array<gpu::render_target, 2> m_targets{};
        std::array<gpu::bind_group, 2> m_bind_groups{};
        gpu::texture m_bound_output{};

        // The inputs the bind groups were built against.
        gpu::texture m_bound_current{};
        gpu::texture m_bound_velocity{};
        gpu::texture m_bound_depth{};

        // The half this frame's record() writes, picked by prepare().
        uint32_t m_draw_index{0};

        // False when the backbuffer dimensions are degenerate; the pass
        // then draws nothing and the scene colour flows on unresolved.
        bool m_enabled{false};
    };
} // namespace rendering_engine
