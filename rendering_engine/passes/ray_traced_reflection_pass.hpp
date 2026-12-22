// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file ray_traced_reflection_pass.hpp
 * @brief The view's reflections traced through the scene's acceleration
 *        structure from the surface target, then denoised, in place of the
 *        screen-space trace.
 */

#pragma once

#include <cstdint>
#include <vector>

#include <rendering_engine/gpu/handle.hpp>
#include <rendering_engine/lighting/traced_lights.hpp>
#include <rendering_engine/passes/frame_resources.hpp>
#include <rendering_engine/passes/pass.hpp>

namespace rendering_engine
{
    /**
     * @brief The view's ray-traced reflections and their denoiser.
     *
     * Runs in the scene stage after the depth pre-pass and before the scene
     * pass, while the renderer runs ray-traced reflections
     * (@c graphics_settings::ray_traced_reflections on a device with
     * @c gpu::device_features::ray_query): the renderer then builds the
     * ray-tracing scene with its surfaces each frame and publishes it
     * (@ref frame_resources::ray_tracing_surfaces), and asks every view's
     * depth pre-pass for the surface target (passes/surface_target.hpp).
     * Three compute dispatches of 8x8 workgroups, the device-free half of
     * which is passes/ray_traced_reflections.hpp:
     *
     * - the trace (@c passes/ray_traced_reflections.hlsl): one ray a pixel
     *   below the roughness cutoff, GGX-sampled, a hit lit by the frame's
     *   lights (up to @ref max_ray_traced_reflection_lights, each with a
     *   shadow ray), the ambient lights and the environment's irradiance at
     *   its normal, and its emission, a miss left to the probes and the
     *   environment;
     * - the temporal accumulation (@c passes/ray_traced_reflection_temporal.hlsl)
     *   into the view's history, reprojected by the camera's motion, which a
     *   camera cut, a resize or a frame without a previous projection
     *   restarts;
     * - the spatial filter (@c passes/ray_traced_reflection_spatial.hlsl),
     *   guided by depth, normal and roughness.
     *
     * The result and the view depth each pixel was traced at are published
     * as @ref frame_resources::ray_traced_reflections; the scene pass binds
     * them in its per-frame group, and @c standard and the material graphs
     * (@c shaders/include/ray_traced_reflections.hlsli) take them in place
     * of the screen-space trace below the cutoff. Skinned and morphed meshes,
     * which the ray-tracing scene leaves out, show only through the
     * screen-space reflections. The pass dispatches nothing, and publishes
     * nothing, without the scene and its surfaces, a camera, the pre-pass's
     * depth or the surface target.
     *
     * Reads the scene depth in the view's convention: reversed, near 1 and
     * far 0 (view_depth.hpp).
     */
    struct ray_traced_reflection_pass : pass
    {
        explicit ray_traced_reflection_pass(gpu::device& device);
        ~ray_traced_reflection_pass() override;

        ray_traced_reflection_pass(const ray_traced_reflection_pass&) = delete;
        ray_traced_reflection_pass& operator=(const ray_traced_reflection_pass&) = delete;

        void prepare(const frame_context& ctx) override;

        void record(gpu::command_encoder& encoder, const frame_context& ctx) override;

        const char* name() const override
        {
            return builtin_passes::ray_traced_reflections;
        }

        void declare_io(pass_io_builder& io) const override
        {
            io.read(frame_resources::scene_depth, gpu::resource_state::shader_read);
            io.read_optional(frame_resources::depth_prepass);
            io.read_optional(frame_resources::surface, gpu::resource_state::shader_read);
            io.read_optional(frame_resources::ray_tracing_surfaces);
            io.write(frame_resources::ray_traced_reflections, gpu::resource_state::storage);
            io.write(frame_resources::ray_traced_reflection_depth, gpu::resource_state::storage);
        }

    private:
        struct view_state;

        gpu::device* m_device{nullptr};
        gpu::shader_module m_trace_shader{};
        gpu::shader_module m_temporal_shader{};
        gpu::shader_module m_spatial_shader{};
        gpu::bind_group_layout m_trace_layout{};
        gpu::bind_group_layout m_temporal_layout{};
        gpu::bind_group_layout m_spatial_layout{};
        gpu::pipeline m_trace_pipeline{};
        gpu::pipeline m_temporal_pipeline{};
        gpu::pipeline m_spatial_pipeline{};
        bool m_supported{false};

        // The frame's lights as the tracers pack them, and the buffer they
        // are written to, grown as they need.
        std::vector<traced_light> m_lights;
        gpu::buffer m_light_buffer{};
        uint32_t m_light_capacity{0};

        // A black cube bound in place of the environment's irradiance
        // while the world has no environment.
        gpu::texture m_no_environment{};

        // What record dispatches this frame.
        bool m_runs{false};
        uint32_t m_trace_offset{0};
        uint32_t m_temporal_offset{0};
        gpu::bind_group m_trace_group{};
        gpu::bind_group m_temporal_group{};
        gpu::bind_group m_spatial_group{};
        uint32_t m_width{0};
        uint32_t m_height{0};
    };
} // namespace rendering_engine
