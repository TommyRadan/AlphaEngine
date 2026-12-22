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
     * @brief Optional depth pre-pass ahead of the @ref scene_pass.
     *
     * Opt-in (@ref frame_context::depth_prepass, from
     * @c rendering_engine::graphics_settings::depth_prepass and
     * @ref renderer::set_depth_prepass). While it is off, or no camera is
     * active, the pass records nothing and the scene pass clears and
     * writes the scene depth itself as it always has; it stays in the
     * pass list either way so the setting can flip at runtime.
     *
     * When it runs it lays the opaque queue's depth into the scene target's
     * depth attachment, through a depth-only render target that imports
     * that attachment (the depth-only targets the shadow passes use),
     * before any colour is shaded. The draw list is the scene pass's own
     * (@ref scene_pass::prepare) — the scene pass prepares and records
     * right after this one and owns the draw list, the per-frame bind group
     * and the choice between loading and clearing the depth. This pass's
     * @ref prepare decides whether it runs (the setting, a camera, a usable
     * target) and, on a frame it runs, publishes its target as
     * @ref frame_resources::depth_prepass, which tells the scene pass's
     * prepare to resolve the depth-only twins; @ref record looks up the
     * @ref frame_resources::scene_view the scene pass published by then and
     * hands its list the depth-only pass to begin and dispatch
     * (@ref depth_prepass_source::record_depth_prepass, in parallel above
     * the draw threshold like the shading pass). The list is layer-filtered
     * and frustum-culled against the camera and sorted by
     * @ref draw_item::sort_key, so the opaque items it draws go
     * front-to-back; the transparent queue and every surface
     * @ref material::draws_in_depth_prepass rejects (blended, not
     * depth-tested or not depth-writing, or a template whose fragment stage
     * decides coverage) are skipped. The scene pass then loads the depth
     * and draws each pre-passed surface with depth writes off and a
     * nearer-or-equal test (@ref material::depth_prepassed_pipeline), so a
     * covered pixel is shaded once, while everything the pre-pass skipped
     * keeps its ordinary test-and-write variant against the same buffer.
     *
     * The depth is a view's: reversed, near 1 and far 0, cleared to 0 and
     * tested with @ref view_depth_compare (view_depth.hpp).
     *
     * Both passes must produce bit-identical depth for a surface. The
     * pre-pass therefore draws each item through its material's own
     * pipeline variant minus the fragment stage
     * (@ref material::depth_prepass_pipeline): the same vertex module
     * (skinning included), vertex layout and rasterizer state, the same
     * per-frame group with the TAA-jittered view-projection, the same
     * pushed per-draw block, into a target of the same extent; and the
     * vertex shaders declare @c gl_Position
     * @c invariant so the two pipelines may not compile the position
     * differently.
     *
     * The pass list sees it write @ref frame_resources::scene_depth, which
     * the scene pass reads (loads) and writes after it. Later depth
     * consumers get the same depth either way.
     *
     * While a pass asks for it (@c frame_context::surface_target), the
     * target also holds the view's **surface target**
     * (passes/surface_target.hpp), cleared to no surface, which the
     * pre-pass draws through each item's surface twin
     * (@ref material::surface_prepass_pipeline: the material's fragment
     * stage compiled to write the surface's normal and roughness where its
     * template has one, depth-only elsewhere) and publishes as
     * @ref frame_resources::surface; the view keeps it while it is asked
     * for.
     */
    struct depth_prepass : pass
    {
        explicit depth_prepass(gpu::device& device);
        ~depth_prepass() override;

        depth_prepass(const depth_prepass&) = delete;
        depth_prepass& operator=(const depth_prepass&) = delete;

        // Decides whether the pass runs this frame, rebuilds the
        // depth-only target over the frame's scene depth when that
        // changed, and publishes it for the scene pass.
        void prepare(const frame_context& ctx) override;

        // Records the depth-only pass through the scene pass's list on a
        // frame @ref prepare decided to run; nothing otherwise, or when no
        // scene view was published.
        void record(gpu::command_encoder& encoder, const frame_context& ctx) override;

        const char* name() const override
        {
            return builtin_passes::depth_prepass;
        }

        void declare_io(pass_io_builder& io) const override
        {
            io.write(frame_resources::scene_depth, gpu::resource_state::depth_write);
            io.write(frame_resources::depth_prepass);
            // While a pass asks for it (frame_context::surface_target).
            io.write(frame_resources::surface, gpu::resource_state::render_target);
            // The scene pass publishes its view while it prepares, after
            // this pass; it is looked up while this pass records.
            io.read_unordered(frame_resources::scene_view);
        }

    private:
        // The device this pass creates its resources on and releases them
        // through; handed in by the renderer and outlives the pass.
        gpu::device* m_device{nullptr};

        struct view_state;

        // The depth-only target of the view being drawn, picked by
        // @ref prepare from what the view keeps: a target over the view's
        // scene depth attachment, rebuilt whenever
        // @ref frame_resources::scene_depth holds another handle (a resize
        // recreates it); the attachment itself stays owned by the view's
        // scene-colour target.
        gpu::render_target m_target{};

        // Whether the target draws the view's surface target this frame.
        bool m_surface{false};

        // Whether this frame's @ref prepare decided the pass runs (and
        // published its target for the scene pass), so @ref record draws.
        bool m_active{false};
    };
} // namespace rendering_engine
