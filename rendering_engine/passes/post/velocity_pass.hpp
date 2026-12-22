// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#pragma once

#include <vector>

#include <core/math/math.hpp>
#include <rendering_engine/gpu/handle.hpp>
#include <rendering_engine/gpu/types.hpp>
#include <rendering_engine/passes/frame_resources.hpp>
#include <rendering_engine/passes/pass.hpp>
#include <rendering_engine/passes/transient_pool.hpp>
#include <rendering_engine/renderables/draw_item.hpp>

namespace rendering_engine
{
    /**
     * @brief Per-pixel screen-space motion vectors for temporal reprojection.
     *
     * Writes, for every pixel, the UV-space displacement of the surface
     * under it since the previous frame: @c velocity = thisFrameUV -
     * lastFrameUV. @ref motion_blur_pass smears the HDR image along it, and
     * @ref taa_pass samples it to reproject its colour
     * history along the motion, so a moving camera keeps a sharp,
     * supersampled image instead of relying on the neighbourhood clamp to
     * hide the misalignment.
     *
     * Every pixel first gets the camera's motion, reconstructed from the
     * scene depth buffer and the camera matrices in a fullscreen draw.
     * Each pixel's depth plus the current inverse view-projection
     * gives its world position; re-projecting that world position through
     * the previous frame's view-projection gives where it sat on screen
     * last frame, and the difference is the motion vector. One
     * @c reprojection matrix (@c prevViewProj * inverse(curViewProj),
     * both unjittered — the previous one is
     * @ref frame_context::prev_view_projection) folds the whole chain into
     * a single transform uploaded per frame. The depth was rasterised with
     * the projection offset by @ref frame_context::jitter, so the shader
     * first subtracts that jitter from the pixel's NDC position: the
     * reconstructed point is then the surface actually under the pixel and
     * both ends of the vector sit on the unjittered pixel grid the history
     * accumulates on, so a static camera yields exactly zero motion and a
     * moving one no Halton-indexed sub-pixel bias.
     *
     * Then the draws that moved on their own since the previous frame
     * (@ref mesh_draw::moved: a changed world matrix or joint palette) are
     * drawn over it, in the same render pass, through pipelines of the
     * pass's own (rigid and skinned triangles, like the shadow passes'
     * casters, lines and points): each vertex is placed by its draw
     * record's current and previous model matrix (and palette;
     * shaders/passes/object_velocity.hlsl), and the fragment writes the
     * difference of the two unjittered projections where it is the surface
     * the scene depth holds — compared in the fragment stage, since the
     * pass has no depth attachment of its own (object_velocity.hlsl,
     * @ref object_fragment_visible). A point is drawn wider than any point
     * material draws it, since the pass does not know the material's size,
     * and writes only where its depth is the scene's within the slack, in
     * front as well as behind (@ref object_point_fragment_visible). Only
     * opaque, depth-writing draws the camera's layers and frustum keep
     * qualify; an instanced draw keeps no per-instance history and moves
     * with the camera, as do transparent surfaces. The
     * maths is @c passes/motion_vectors.hpp, shared with the unit tests.
     *
     * Runs after the scene/skybox passes (so the depth buffer is final) and
     * before its consumers, @ref motion_blur_pass and @ref taa_pass. The
     * result is an @c rg16f target holding the signed motion; it
     * is published as @ref frame_resources::velocity so they can sample
     * it. The pass
     * is always in the chain, but @ref record draws only while one of them
     * runs (temporal AA is on or @ref motion_blur_active holds), so with
     * both off it costs nothing. Pipeline state mirrors the other
     * fullscreen-triangle passes (depth off, blend off, no culling). A
     * degenerate backbuffer leaves the pass disabled; a frame with no
     * camera, or without a usable previous view-projection (the first
     * camera frame, a camera switch), reports zero motion.
     *
     * Reads the scene depth in the view's convention: reversed, near 1 and
     * far 0 (view_depth.hpp).
     */
    struct velocity_pass : pass
    {
        // A zero @p width or @p height (a degenerate drawable) leaves the
        // pass disabled; the velocity target is each view's transient. The
        // scene depth the
        // pass samples is not a constructor input: it is looked up every
        // frame (@ref frame_resources::scene_depth), and the input bind
        // group is (re)built whenever that handle differs from the one it
        // was last built against, so a resized scene target is picked up
        // without any re-plumbing.
        velocity_pass(gpu::device& device, uint32_t width, uint32_t height);
        ~velocity_pass() override;

        velocity_pass(const velocity_pass&) = delete;
        velocity_pass& operator=(const velocity_pass&) = delete;

        // Publishes the motion-vector texture, decides what the frame does
        // (nothing, a clear to zero motion, or the reprojection draw),
        // uploads the reprojection block and rebinds the scene depth when
        // its handle changed.
        void prepare(const frame_context& ctx) override;

        void record(gpu::command_encoder& encoder, const frame_context& ctx) override;

        const char* name() const override
        {
            return builtin_passes::velocity;
        }

        void declare_io(pass_io_builder& io) const override
        {
            io.read(frame_resources::scene_depth, gpu::resource_state::shader_read);
            // A full-resolution rg16f transient: the signed two-channel
            // motion at half precision. It lives until the last pass that
            // samples the motion vectors.
            io.create(frame_resources::velocity,
                      {gpu::texture_format::rg16_float, 0, false},
                      gpu::resource_state::render_target);
        }

    private:
        // The device this pass creates its resources on and releases them
        // through; handed in by the renderer and outlives the pass.
        gpu::device* m_device{nullptr};

        // Builds an input bind group against @p scene_depth and the
        // reprojection UBO.
        gpu::bind_group build_bind_group(gpu::texture scene_depth);

        // Builds an object pipeline over @p vertex_shader and
        // @p fragment_shader: rigid (@p skinned false) or skinned, drawing
        // @p topology.
        gpu::pipeline create_object_pipeline(gpu::shader_module vertex_shader,
                                             gpu::shader_module fragment_shader,
                                             bool skinned,
                                             gpu::primitive_topology topology);

        // The object pipeline that draws @p item: by its material's
        // topology, and for triangles whether it is skinned.
        gpu::pipeline object_pipeline(const draw_item& item) const;

        // Collects this frame's moved draws into @ref m_moved (see the
        // class comment).
        void collect_moved_draws(const frame_context& ctx);

        gpu::shader_module m_vertex_shader{};
        gpu::shader_module m_fragment_shader{};

        // The object pipelines' stages: the vertex stage without and with
        // SKINNED, and the fragment stage the triangle and line pipelines
        // share; the point pipeline's two stages, with POINTS.
        gpu::shader_module m_object_vertex_shader{};
        gpu::shader_module m_skinned_object_vertex_shader{};
        gpu::shader_module m_object_fragment_shader{};
        gpu::shader_module m_point_object_vertex_shader{};
        gpu::shader_module m_point_object_fragment_shader{};

        gpu::buffer m_vertex_buffer{};
        // This frame's reprojection block in the device's upload buffer.
        uint32_t m_reproj_offset{0};

        // {sceneDepth @0, reprojection @1}.
        gpu::bind_group_layout m_layout{};
        gpu::pipeline m_pipeline{};

        // The draw-data group's layout (slot 1 of the object pipelines) and
        // the object pipelines.
        gpu::bind_group_layout m_draw_layout{};
        gpu::pipeline m_object_pipeline{};
        gpu::pipeline m_skinned_object_pipeline{};
        gpu::pipeline m_line_object_pipeline{};
        gpu::pipeline m_point_object_pipeline{};

        // This frame's moved draws, collected by prepare().
        std::vector<draw_item> m_moved;

        // What this view's record() draws with, picked by prepare(): the
        // target over the view's velocity transient and the input group over
        // its scene depth, which each view keeps (a view_transient and a
        // view_bind_group).
        gpu::render_target m_target{};
        gpu::bind_group m_bind_group{};

        // False when the backbuffer dimensions are degenerate (no settings,
        // zero-sized window); record() then no-ops and nothing is
        // published.
        bool m_enabled{false};

        // What this frame's record() does, decided by prepare(): nothing
        // (disabled, or no consumer this frame), clear the target to zero
        // motion (no camera or no scene depth), or draw the reprojection.
        enum class frame_action
        {
            none,
            clear,
            draw,
        };
        frame_action m_action{frame_action::none};
    };
} // namespace rendering_engine
