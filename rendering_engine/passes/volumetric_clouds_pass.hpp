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
     * @brief Volumetric clouds (@ref cloud_settings), raymarched at a quarter
     *        of the view's resolution, accumulated over frames and blended
     *        over the sky.
     *
     * Three fullscreen stages per view:
     *
     *  1. March (a quarter of the view's resolution, rounded up, into the
     *     frame graph's transient): @c shaders/passes/volumetric_clouds.hlsl
     *     marches the layer along each texel's view ray, lit by the light
     *     @ref compute_cloud_lighting gives (the atmosphere's sun and sky
     *     while one is drawn), its start jittered per texel and frame, and
     *     seen through the air of the view's aerial perspective volume at the
     *     clouds' distance.
     *  2. Temporal: @c volumetric_clouds_temporal.hlsl blends the march into
     *     the view's history, reprojected by view ray alone (the clouds lie
     *     too far for the camera's movement to shift them) and held to the
     *     march's neighbourhood. The history is two textures of the march's
     *     size the view keeps, written in turn.
     *  3. Composite: @c volumetric_clouds_composite.hlsl draws the history
     *     at the far plane (depth 0, @ref view_depth_far) with the depth
     *     test on, as the sky is drawn, so the clouds cover only the sky,
     *     blending the sky by their transmittance and adding their light.
     *
     * The noises the clouds are carved from (@ref generate_cloud_shape_noise,
     * @ref generate_cloud_detail_noise, @ref generate_cloud_weather) are
     * generated over the frame's job pool and uploaded the first frame the
     * clouds are drawn, then kept.
     *
     * Always in the pass list, after the skybox; it draws nothing while
     * @ref frame_context::clouds is disabled or no camera is active.
     */
    struct volumetric_clouds_pass : pass
    {
        explicit volumetric_clouds_pass(gpu::device& device);
        ~volumetric_clouds_pass() override;

        volumetric_clouds_pass(const volumetric_clouds_pass&) = delete;
        volumetric_clouds_pass& operator=(const volumetric_clouds_pass&) = delete;

        // Builds the noises the first time, follows the view's march
        // transient and history, and uploads the march's and the temporal
        // stage's blocks.
        void prepare(const frame_context& ctx) override;

        void record(gpu::command_encoder& encoder, const frame_context& ctx) override;

        const char* name() const override
        {
            return builtin_passes::volumetric_clouds;
        }

        void declare_io(pass_io_builder& io) const override
        {
            // The composite blends over the scene colour at the far plane,
            // tested against the scene depth, which it loads and stores, as
            // the skybox does.
            io.read(frame_resources::scene_color);
            io.write(frame_resources::scene_color, gpu::resource_state::render_target);
            io.read(frame_resources::scene_depth);
            io.write(frame_resources::scene_depth, gpu::resource_state::depth_write);
            // The clouds are seen through the air in front of them, on a
            // frame the aerial perspective pass ran.
            io.read_optional(frame_resources::aerial_perspective, gpu::resource_state::shader_read);
            // The march, at a quarter of the view's size, rounded up.
            io.create(march_transient, {gpu::texture_format::rgba16_float, 2, true});
        }

        // The name of the pass's transient.
        static constexpr const char* march_transient = "volumetric_clouds_march";

        // The noises' sizes: the shape and detail volumes' sides, the weather
        // map's.
        static constexpr uint32_t shape_noise_size = 64;
        static constexpr uint32_t detail_noise_size = 32;
        static constexpr uint32_t weather_size = 256;

        // How much of the history each frame keeps.
        static constexpr float history_weight = 0.9f;

    private:
        struct view_state;

        // Generates and uploads the three noises, once.
        void build_noise(core::job_pool* jobs);

        // Builds the march's group over the noises and @p aerial_perspective,
        // or the stand-in when it is invalid, again only when that changes.
        void bind_march(gpu::texture aerial_perspective);

        // The device this pass creates its resources on and releases them
        // through; handed in by the renderer and outlives the pass.
        gpu::device* m_device{nullptr};

        gpu::shader_module m_fullscreen_shader{};
        gpu::shader_module m_march_shader{};
        gpu::shader_module m_temporal_shader{};
        gpu::shader_module m_composite_vertex_shader{};
        gpu::shader_module m_composite_fragment_shader{};
        gpu::buffer m_vertex_buffer{};

        gpu::texture m_shape_noise{};
        gpu::texture m_detail_noise{};
        gpu::texture m_weather{};
        // A texel bound while the view has no aerial perspective, never read.
        gpu::texture m_no_aerial_perspective{};
        gpu::texture m_bound_aerial_perspective{};

        // March: {block @0, shape @1, detail @2, weather @3, aerial
        // perspective @4}; temporal:
        // {block @0, march @1, history @2}; composite: {history @0}.
        gpu::bind_group_layout m_march_layout{};
        gpu::bind_group_layout m_temporal_layout{};
        gpu::bind_group_layout m_composite_layout{};
        gpu::bind_group m_march_group{};

        gpu::pipeline m_march_pipeline{};
        gpu::pipeline m_temporal_pipeline{};
        gpu::pipeline m_composite_pipeline{};

        // What this view's record() draws with, picked by prepare().
        gpu::render_target m_march_target{};
        gpu::render_target m_history_target{};
        gpu::render_target m_scene_target{};
        gpu::bind_group m_temporal_group{};
        gpu::bind_group m_composite_group{};
        uint32_t m_march_offset{0};
        uint32_t m_temporal_offset{0};

        // Whether this view's record() draws, decided by prepare().
        bool m_draws{false};
    };
} // namespace rendering_engine
