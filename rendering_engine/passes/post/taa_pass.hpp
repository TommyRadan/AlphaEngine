// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#pragma once

#include <array>
#include <cstdint>
#include <optional>

#include <rendering_engine/gpu/handle.hpp>
#include <rendering_engine/passes/frame_resources.hpp>
#include <rendering_engine/passes/pass.hpp>
#include <rendering_engine/passes/transient_pool.hpp>

namespace rendering_engine
{
    /**
     * @brief One view's temporal-AA history: the accumulated image of the
     *        frames the view's camera rendered, as a ping-pong pair of
     *        @c rgba16f textures.
     *
     * The resolve writes one half while sampling the other (the previous
     * frame's resolve), and the roles swap every frame, so no copy is
     * needed. The history belongs to the camera it was accumulated from
     * (@ref camera) and is unusable (@ref valid false) before its first
     * frame, after a resize, across a camera change, a camera cut or a frame
     * without a camera, and after a frame temporal AA did not run. There is one per view; the renderer draws one view
     * today.
     */
    struct taa_view_history
    {
        std::array<gpu::texture, 2> textures{};
        uint32_t width{0};
        uint32_t height{0};

        // The half the next resolve writes; the other holds the history.
        uint32_t write_index{0};

        camera_proxy_handle camera{};
        bool valid{false};

        // The frame index of the last frame the history was resolved in;
        // a frame that does not follow it (temporal AA was off in between)
        // restarts the history.
        std::optional<uint64_t> last_frame;
    };

    /**
     * @brief Temporal anti-aliasing resolve on the HDR scene colour.
     *
     * Where FXAA smooths one frame spatially, TAA accumulates many
     * sub-pixel-jittered frames into one stable, supersampled image. The
     * scene pass jitters the projection by the Halton(2,3) offset the
     * renderer publishes in @ref frame_context::jitter each frame, so every
     * frame samples the scene at a slightly different sub-pixel position,
     * and this pass blends those frames over time.
     *
     * It runs in HDR, right after the velocity pass and the volumetric fog
     * and ahead of motion blur, bloom, auto exposure and tonemap, so those
     * all see the resolved, stable image rather than the jittered one, and
     * HDR highlights do not flicker. The resolve
     * (shaders/passes/taa_resolve.frag.glsl, its maths in
     * @c taa_resolve_math.hpp) dilates the motion vectors to the closest
     * depth of each pixel's 3x3 neighbourhood, fetches the reprojected
     * history through a Catmull-Rom filter, clips it into the
     * neighbourhood's YCoCg variance box and blends it with the current
     * frame with luma-weighted weights.
     *
     * The history is the pass's own (@ref taa_view_history, @c rgba16f),
     * declared to the frame graph as the unordered @c "taa_history" it
     * reads and writes. The resolve writes it and, in the same draw, a new
     * version of @ref frame_resources::scene_color, a transient the pass
     * creates under that name: bloom composites into the scene colour in
     * place, which must not reach the history. The passes after it read
     * the new version as they read the scene colour before.
     *
     * The history restarts from the current image alone (history weight
     * 0) on the first frame, whenever the frame's camera differs from the
     * one it was accumulated from, on a camera cut
     * (@ref frame_context::camera_cut), on a no-camera frame, after a
     * resize and on the first frame after temporal AA is switched back on.
     * The renderer enables the pass while @c post.taa.enabled holds, which
     * can change at runtime; FXAA is the alternative to it, not a pass
     * after it.
     */
    struct taa_pass : pass
    {
        // @p width / @p height are the backbuffer dimensions the history is
        // sized against.
        taa_pass(gpu::device& device, uint32_t width, uint32_t height);
        ~taa_pass() override;

        taa_pass(const taa_pass&) = delete;
        taa_pass& operator=(const taa_pass&) = delete;

        // Restarts the history on a camera change, follows the scene colour
        // transient, rebinds the inputs when their handles changed, uploads
        // the frame's resolve parameters and publishes the new scene colour.
        void prepare(const frame_context& ctx) override;

        // Draws the resolve into the history half and the scene colour.
        void record(gpu::command_encoder& encoder, const frame_context& ctx) override;

        const char* name() const override
        {
            return builtin_passes::taa;
        }

        void declare_io(pass_io_builder& io) const override
        {
            io.read(frame_resources::scene_color, gpu::resource_state::shader_read);
            io.read(frame_resources::velocity, gpu::resource_state::shader_read);
            io.read(frame_resources::scene_depth, gpu::resource_state::shader_read);
            // The history is last frame's resolve, which this pass keeps to
            // itself rather than publishing.
            io.read_unordered("taa_history");
            io.write("taa_history");
            // The resolved scene colour, a full-resolution rgba16f transient
            // under the scene colour's own name, so it lives until the last
            // pass that reads the scene colour.
            io.create(frame_resources::scene_color,
                      {gpu::texture_format::rgba16_float, 0, false},
                      gpu::resource_state::render_target);
        }

        // Recreates the history at the new drawable size and drops it (the
        // next frame resolves from the current image alone).
        void resize(uint32_t width, uint32_t height) override;

    private:
        // The device this pass creates its resources on and releases them
        // through; handed in by the renderer and outlives the pass.
        gpu::device* m_device{nullptr};

        // (Re)creates @p history's two textures at @p width x @p height.
        void create_history(taa_view_history& history, uint32_t width, uint32_t height);
        void destroy_history(taa_view_history& history);

        // Rebuilds, for each history half, the two-attachment target the
        // resolve writes (that half, then the scene colour transient).
        void rebuild_targets();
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

        // The scene colour transient this pass resolves into, and the
        // two-attachment targets and bind groups per history half.
        transient_target m_output{};
        std::array<gpu::render_target, 2> m_targets{};
        std::array<gpu::bind_group, 2> m_bind_groups{};

        // The inputs the bind groups were built against.
        gpu::texture m_bound_current{};
        gpu::texture m_bound_velocity{};
        gpu::texture m_bound_depth{};

        // The half this frame's record() writes, picked by prepare(), and
        // whether it draws at all.
        uint32_t m_draw_index{0};
        bool m_draw{false};

        // False when the backbuffer dimensions are degenerate; the pass
        // then publishes nothing and the scene colour flows on unresolved.
        bool m_enabled{false};
    };
} // namespace rendering_engine
