// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#pragma once

#include <array>
#include <cstdint>

#include <rendering_engine/gpu/handle.hpp>
#include <rendering_engine/gpu/render_target.hpp>
#include <rendering_engine/passes/frame_resources.hpp>
#include <rendering_engine/passes/pass.hpp>

namespace rendering_engine::debug_draw
{
    /**
     * @brief The editor's ground grid (@ref infinite_grid) drawn after the
     *        temporal-AA resolve, unjittered.
     *
     * Drawn in the scene pass, the grid is cast through the jittered view
     * like everything else, so its one-pixel analytic lines move by the
     * projection jitter every frame; the resolve cannot hold lines that
     * thin and that contrasted steady, and the grid shimmers with the
     * camera still. This pass draws it instead while temporal AA runs: a
     * fullscreen triangle over the resolved HDR scene colour
     * (@ref frame_resources::scene_color, which the resolve publishes),
     * through @c shaders/passes/editor_grid.hlsl, which casts each pixel's
     * ray through the scene pass's per-frame group bound with its
     * unjittered offsets (@ref scene_view_data::overlay_frame_offsets) and
     * shades the ground plane as the grid material does, so every pixel of
     * the grid is the same from one frame to the next. It runs before
     * motion blur, bloom, auto exposure and tonemap, which treat it as the
     * scene pass's grid was treated. The scene occludes it through the
     * scene depth (@ref frame_resources::scene_depth), sampled with a
     * tolerance of the grid's depth change across one render texel, since
     * that depth carries the jitter and the render resolution (see the
     * shader).
     *
     * The renderer registers it in tools builds right after the temporal
     * upscaler (@ref builtin_passes::taa), disabled, and enables it while
     * the grid is shown and temporal AA runs, when the grid's own proxy is
     * hidden from the scene pass (@ref infinite_grid::set_after_resolve).
     * It draws nothing without a camera or a scene view.
     *
     * Reads the scene depth in the view's convention: reversed, near 1 and
     * far 0 (view_depth.hpp).
     */
    struct grid_pass : pass
    {
        // @p frame_layout is the scene pass's per-frame layout, which the
        // pipeline takes at slot 0; @p fade_distance is the grid's, baked
        // into the shader as the grid material bakes it.
        grid_pass(gpu::device& device, gpu::bind_group_layout frame_layout, float fade_distance);
        ~grid_pass() override;

        grid_pass(const grid_pass&) = delete;
        grid_pass& operator=(const grid_pass&) = delete;

        void prepare(const frame_context& ctx) override;
        void record(gpu::command_encoder& encoder, const frame_context& ctx) override;

        const char* name() const override
        {
            return builtin_passes::editor_grid;
        }

        void declare_io(pass_io_builder& io) const override
        {
            io.read_optional(frame_resources::scene_view);
            io.read(frame_resources::scene_depth, gpu::resource_state::shader_read);
            io.read(frame_resources::scene_color, gpu::resource_state::render_target);
            io.write(frame_resources::scene_color);
        }

    private:
        gpu::device* m_device{nullptr};

        gpu::shader_module m_vertex_shader{};
        gpu::shader_module m_fragment_shader{};
        gpu::buffer m_vertex_buffer{};
        gpu::bind_group_layout m_depth_layout{};
        gpu::pipeline m_pipeline{};

        // This view's state, decided by prepare(): among it the group over
        // the view's scene depth, which each view keeps (a view_bind_group,
        // rebuilt when a resize recreates the depth).
        gpu::bind_group m_depth_group{};
        bool m_draws{false};
        gpu::render_target m_target{};
        gpu::bind_group m_frame_group{};
        std::array<uint32_t, scene_frame_block_count> m_frame_offsets{};
    };
} // namespace rendering_engine::debug_draw
