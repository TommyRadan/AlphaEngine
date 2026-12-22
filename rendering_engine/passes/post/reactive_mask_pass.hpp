// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#pragma once

#include <vector>

#include <rendering_engine/gpu/handle.hpp>
#include <rendering_engine/gpu/types.hpp>
#include <rendering_engine/passes/frame_resources.hpp>
#include <rendering_engine/passes/pass.hpp>
#include <rendering_engine/passes/transient_pool.hpp>
#include <rendering_engine/renderables/draw_item.hpp>

namespace rendering_engine
{
    /**
     * @brief The reactive mask a temporal upscaler reads: where, and how
     *        far, to trust the current frame over its history.
     *
     * Draws, into an @c r8_unorm transient at the render resolution
     * (@ref frame_resources::reactive_mask), every draw the view's camera
     * sees whose material is reactive (@ref material::reactive above 0),
     * each writing its reactive value; overlapping draws keep the largest.
     * The value follows FidelityFX FSR 2's convention for its
     * reactive mask, which @ref fsr2_pass hands its depth clip kernel: 0
     * accumulates as usual, 1 takes the current frame alone. A surface the
     * history cannot follow, such as one with no motion vectors of its own
     * (particles) or one whose shading changes faster than it moves, is
     * marked so it keeps its contrast instead of fading into the history.
     *
     * Each draw is placed by its draw record's current model matrix (and
     * joint palette) through the jittered view-projection the scene pass
     * rasterised with, through pipelines of the pass's own (rigid and
     * skinned triangles, lines, points; shaders/passes/reactive_mask.hlsl).
     * The pass has no depth attachment: the fragment stage compares with the
     * scene depth and keeps a fragment that is not behind the surface there,
     * with the velocity pass's slack (@ref object_fragment_visible), so a
     * transparent surface marks the pixels it is seen in. A point draw is
     * drawn wider than any point material draws it and marks only the pixels
     * its own depth is in (@ref object_point_fragment_visible), so a
     * reactive point draw writes its depth. An instanced draw is not
     * marked: its instances are placed by records the pass does not read.
     *
     * Runs in the post stage after the velocity pass. The target is cleared
     * to 0 every frame something reads it and nothing else is drawn when no
     * draw is reactive; while nothing reads it (temporal AA, which takes no
     * mask) the frame graph culls the pass and allocates no target.
     *
     * Reads the scene depth in the view's convention: reversed, near 1 and
     * far 0 (view_depth.hpp).
     */
    struct reactive_mask_pass : pass
    {
        // A zero @p width or @p height (a degenerate drawable) leaves the
        // pass disabled.
        reactive_mask_pass(gpu::device& device, uint32_t width, uint32_t height);
        ~reactive_mask_pass() override;

        reactive_mask_pass(const reactive_mask_pass&) = delete;
        reactive_mask_pass& operator=(const reactive_mask_pass&) = delete;

        // Publishes the view's mask, collects the reactive draws and
        // uploads each one's block.
        void prepare(const frame_context& ctx) override;

        void record(gpu::command_encoder& encoder, const frame_context& ctx) override;

        const char* name() const override
        {
            return builtin_passes::reactive_mask;
        }

        void declare_io(pass_io_builder& io) const override
        {
            io.read(frame_resources::scene_depth, gpu::resource_state::shader_read);
            io.create(frame_resources::reactive_mask,
                      {gpu::texture_format::r8_unorm, 0, false},
                      gpu::resource_state::render_target);
        }

    private:
        // One draw of the frame: the draw and the offset of its block in the
        // device's upload buffer.
        struct reactive_draw
        {
            draw_item item;
            uint32_t block_offset{0};
        };

        gpu::bind_group build_bind_group(gpu::texture scene_depth);
        gpu::pipeline create_pipeline(gpu::shader_module vertex_shader,
                                      gpu::shader_module fragment_shader,
                                      bool skinned,
                                      gpu::primitive_topology topology);

        // The pipeline that draws @p item: by its material's topology, and
        // for triangles whether it is skinned.
        gpu::pipeline pipeline_for(const draw_item& item) const;

        gpu::device* m_device{nullptr};
        bool m_enabled{false};

        // The vertex stage without and with SKINNED and with POINTS, and the
        // fragment stage without and with POINTS.
        gpu::shader_module m_vertex_shader{};
        gpu::shader_module m_skinned_vertex_shader{};
        gpu::shader_module m_point_vertex_shader{};
        gpu::shader_module m_fragment_shader{};
        gpu::shader_module m_point_fragment_shader{};

        // {sceneDepth @0, the draw's block @1 (dynamic)} and the draw-data
        // group's layout (slot 1).
        gpu::bind_group_layout m_layout{};
        gpu::bind_group_layout m_draw_layout{};

        gpu::pipeline m_pipeline{};
        gpu::pipeline m_skinned_pipeline{};
        gpu::pipeline m_line_pipeline{};
        gpu::pipeline m_point_pipeline{};

        // What this view's record() draws: the target over the view's mask
        // transient, the input group over its scene depth and the frame's
        // reactive draws, or only the clear when there are none.
        gpu::render_target m_target{};
        gpu::bind_group m_bind_group{};
        std::vector<reactive_draw> m_draws;
        bool m_clear{false};
    };
} // namespace rendering_engine
