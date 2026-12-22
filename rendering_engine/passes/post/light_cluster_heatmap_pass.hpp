// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#pragma once

#include <array>
#include <cstdint>

#include <rendering_engine/gpu/handle.hpp>
#include <rendering_engine/gpu/render_target.hpp>
#include <rendering_engine/passes/frame_resources.hpp>
#include <rendering_engine/passes/pass.hpp>

namespace rendering_engine
{
    /**
     * @brief A debug view of the light clusters: each pixel's cluster light
     *        count as a heat map over the tonemapped image.
     *
     * Draws a fullscreen triangle into the LDR target after the tonemap
     * (@c shaders/passes/light_cluster_heatmap.hlsl), blended over
     * it: for every pixel the scene drew, it unprojects the scene depth,
     * finds the pixel's cluster as the lit materials do and colours it by
     * how many lights the cluster lists, from dark blue (none) to red, and
     * white for a full cluster. It binds the scene pass's per-frame group
     * (@ref frame_resources::scene_view) for the view and the cluster lists.
     *
     * The renderer registers it disabled; the editor's Helpers panel turns
     * it on and off (@c renderer::set_pass_enabled with
     * @ref builtin_passes::light_cluster_heatmap). It draws nothing without
     * a camera or a scene view.
     *
     * Reads the scene depth in the view's convention: reversed, near 1 and
     * far 0 (view_depth.hpp).
     */
    struct light_cluster_heatmap_pass : pass
    {
        // @p frame_layout is the scene pass's per-frame layout, which the
        // pipeline takes at slot 0.
        light_cluster_heatmap_pass(gpu::device& device, gpu::bind_group_layout frame_layout);
        ~light_cluster_heatmap_pass() override;

        light_cluster_heatmap_pass(const light_cluster_heatmap_pass&) = delete;
        light_cluster_heatmap_pass& operator=(const light_cluster_heatmap_pass&) = delete;

        void prepare(const frame_context& ctx) override;
        void record(gpu::command_encoder& encoder, const frame_context& ctx) override;

        const char* name() const override
        {
            return builtin_passes::light_cluster_heatmap;
        }

        void declare_io(pass_io_builder& io) const override
        {
            io.read_optional(frame_resources::scene_view);
            io.read(frame_resources::scene_depth);
            io.read(frame_resources::ldr_color);
            io.write(frame_resources::ldr_color);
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
} // namespace rendering_engine
