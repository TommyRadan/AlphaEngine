// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file screen_probe_pass.hpp
 * @brief Dynamic global illumination's screen probes: traced into the
 *        surface cache and gathered into each pixel's diffuse light.
 */

#pragma once

#include <cstdint>

#include <rendering_engine/gpu/handle.hpp>
#include <rendering_engine/passes/frame_resources.hpp>
#include <rendering_engine/passes/pass.hpp>

namespace rendering_engine
{
    /**
     * @brief The view's screen probes and their gather.
     *
     * Runs in the scene stage after the depth pre-pass and before the scene
     * pass while the renderer runs dynamic global illumination
     * (@c graphics_settings::global_illumination @c dynamic, on a device
     * with compute): on a device with ray queries the renderer then builds
     * the ray-tracing scene with its surfaces each frame and writes the
     * surface cache's trace records in its instance order
     * (@c surface_cache::update_trace_records); without them, or with
     * @c graphics_settings::screen_probes_distance_field, it keeps the
     * global distance field instead and writes them by proxy handle index
     * (@c surface_cache::update_trace_records_by_proxy), the index the
     * field's instance textures name. Either way it publishes what the
     * probes trace as @ref frame_resources::screen_probe_scene and asks
     * every view's depth pre-pass for the surface target. Two compute
     * dispatches, whose device-free half is lighting/screen_probes.hpp:
     *
     * - the trace (@c passes/screen_probe_trace.hlsl): a workgroup per
     *   probe of @ref screen_probe_spacing pixels square, dispatched as the
     *   grid of probes, a ray per invocation through the ray-tracing scene,
     *   a hit bringing back the radiance the surface cache holds there (its
     *   own emission and albedo under the ambient where the cache holds
     *   none), a miss the ambient lights and the environment's irradiance;
     *   through the field (compiled with @c AE_SCREEN_PROBE_FIELD), a sphere
     *   trace whose hit's proxy is the one the field's instance texture
     *   names there and whose normal is the field's gradient, lit by the
     *   ambient times a neutral albedo where the cache holds no card for it;
     *   the rays' order-one harmonics blended into those the probe's tile
     *   held the frame before, at the same depth, which a camera cut, a
     *   resize or a frame without them restarts;
     * - the gather (@c passes/screen_probe_gather.hlsl): each pixel the
     *   irradiance about its normal of the four probes around it, weighted
     *   bilinearly and by depth, over pi.
     *
     * The result is published as @ref frame_resources::screen_probe_irradiance,
     * which the scene pass binds in its per-frame group, and the lit
     * materials' @c scene_diffuse_irradiance (@c shaders/include/baked_lighting.hlsli)
     * takes it in place of the lightmaps, the irradiance volumes and the
     * environment where it holds the pixel. The surface cache's radiance is
     * the one its lighting pass left the frame before. The pass dispatches
     * nothing, and publishes nothing, without the scene, the cache, a
     * camera, the pre-pass's depth or the surface target.
     *
     * Reads the scene depth in the view's convention: reversed, near 1 and
     * far 0 (view_depth.hpp).
     */
    struct screen_probe_pass : pass
    {
        explicit screen_probe_pass(gpu::device& device);
        ~screen_probe_pass() override;

        screen_probe_pass(const screen_probe_pass&) = delete;
        screen_probe_pass& operator=(const screen_probe_pass&) = delete;

        void prepare(const frame_context& ctx) override;

        void record(gpu::command_encoder& encoder, const frame_context& ctx) override;

        const char* name() const override
        {
            return builtin_passes::screen_probes;
        }

        void declare_io(pass_io_builder& io) const override
        {
            io.read(frame_resources::scene_depth, gpu::resource_state::shader_read);
            io.read_optional(frame_resources::depth_prepass);
            io.read_optional(frame_resources::surface, gpu::resource_state::shader_read);
            io.read_optional(frame_resources::screen_probe_scene);
            io.read_optional(frame_resources::surface_cache);
            io.read_optional(frame_resources::global_distance_field);
            io.write(frame_resources::screen_probe_irradiance, gpu::resource_state::storage);
        }

    private:
        struct view_state;

        gpu::device* m_device{nullptr};
        gpu::shader_module m_trace_shader{};
        gpu::shader_module m_gather_shader{};
        gpu::bind_group_layout m_trace_layout{};
        gpu::bind_group_layout m_gather_layout{};
        gpu::pipeline m_trace_pipeline{};
        gpu::pipeline m_gather_pipeline{};
        // The trace through the global distance field.
        gpu::shader_module m_field_shader{};
        gpu::bind_group_layout m_field_layout{};
        gpu::pipeline m_field_pipeline{};
        bool m_supported{false};

        // A black cube bound in place of the environment's irradiance
        // while the world has no environment.
        gpu::texture m_no_environment{};

        // What record dispatches this frame.
        bool m_runs{false};
        uint32_t m_offset{0};
        gpu::pipeline m_trace{};
        gpu::bind_group m_trace_group{};
        gpu::bind_group m_gather_group{};
        uint32_t m_columns{0};
        uint32_t m_rows{0};
        uint32_t m_width{0};
        uint32_t m_height{0};
    };
} // namespace rendering_engine
