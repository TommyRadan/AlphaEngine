// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#pragma once

#include <array>
#include <cstdint>

#include <core/math/mat4.hpp>
#include <core/math/vec4.hpp>
#include <rendering_engine/gpu/handle.hpp>
#include <rendering_engine/passes/frame_resources.hpp>
#include <rendering_engine/passes/pass.hpp>
#include <rendering_engine/passes/transient_pool.hpp>

namespace rendering_engine
{
    /**
     * @brief The std140 block a stage of the subsurface blur reads (@c SubsurfaceBlur in
     *        shaders/passes/subsurface_blur.hlsl).
     */
    struct subsurface_blur_params
    {
        /// xy the direction of the taps, one pixel long; z 1 for the first stage, 0 for the second; w the taps.
        core::math::vec4 direction{};
        /// x the pixels a world unit spans at a view depth of 1; yzw unused.
        core::math::vec4 lens{};
        /// The camera's unjittered inverse projection, which turns the scene depth into a view depth.
        core::math::mat4 inverse_projection{};
    };

    static_assert(sizeof(subsurface_blur_params) == 96, "SubsurfaceBlur is two vec4s and a mat4");

    /**
     * @brief The block of one stage: @p first for the horizontal stage over the scene colour, else the vertical one
     *        over the first's blur, with @p taps taps, for a camera of @p projection over an image @p height pixels
     *        high.
     */
    subsurface_blur_params
    make_subsurface_blur_params(bool first, int taps, const core::math::mat4& projection, uint32_t height);

    /**
     * @brief The screen-space subsurface diffusion, after Jimenez et al. ("Separable Subsurface Scattering", 2015):
     *        the diffuse light of the surfaces with a scattering profile blurred across the screen by the profile,
     *        their specular left sharp.
     *
     * While the diffusion runs for a view (@ref subsurface_diffusion_active: the settings enable it above the low
     * quality and the frame draws a scattering material), the scene pass's @ref view_globals tell the scattering
     * materials so, and they write their diffuse and the rest of their light apart on a checkerboard, with their
     * profile's number (@ref subsurface_profiles) in the alpha (shaders/include/subsurface.hlsli). Right after the
     * scene pass this pass draws three fullscreen stages: the horizontal blur of the diffuse into a transient, the
     * vertical blur of that with the rest of the light added back into a second, and a composite of the second over
     * the scene colour where a profile was, so the sky, the particles and everything after draw over the result.
     *
     * Always in the pass list; on a frame the diffusion does not run it records nothing, and the scattering
     * materials pre-integrate their scattering instead.
     *
     * Reads the scene depth in the view's convention: reversed, near 1 and
     * far 0 (view_depth.hpp).
     */
    struct subsurface_scattering_pass : pass
    {
        explicit subsurface_scattering_pass(gpu::device& device);
        ~subsurface_scattering_pass() override;

        subsurface_scattering_pass(const subsurface_scattering_pass&) = delete;
        subsurface_scattering_pass& operator=(const subsurface_scattering_pass&) = delete;

        void prepare(const frame_context& ctx) override;

        void record(gpu::command_encoder& encoder, const frame_context& ctx) override;

        const char* name() const override
        {
            return builtin_passes::subsurface_scattering;
        }

        void declare_io(pass_io_builder& io) const override
        {
            // Both blurs sample the scene colour and its depth; the
            // composite writes back into the scene colour, in place.
            io.read(frame_resources::scene_depth, gpu::resource_state::shader_read);
            io.read(frame_resources::scene_color, gpu::resource_state::shader_read);
            io.write(frame_resources::scene_color);
            // The two blurs at the scene's resolution, rgba16f, which only
            // this pass uses.
            io.create(horizontal_transient, {gpu::texture_format::rgba16_float, 0, false});
            io.create(vertical_transient, {gpu::texture_format::rgba16_float, 0, false});
        }

        // The names of the pass's transients.
        static constexpr const char* horizontal_transient = "subsurface_horizontal";
        static constexpr const char* vertical_transient = "subsurface_vertical";

    private:
        struct view_state;

        // Builds @p state's blur and composite groups over the scene
        // colour, its depth and the view's transients.
        void rebuild_bind_groups(view_state& state, gpu::texture scene_color, gpu::texture scene_depth);

        gpu::device* m_device{nullptr};

        gpu::shader_module m_vertex_shader{};
        gpu::shader_module m_blur_shader{};
        gpu::shader_module m_composite_shader{};
        gpu::buffer m_vertex_buffer{};

        // The blurs' group: {source @0, scene colour @1, scene depth @2,
        // params @3, profiles @4}; the composite's: {blurred @0}.
        gpu::bind_group_layout m_blur_layout{};
        gpu::bind_group_layout m_composite_layout{};
        gpu::pipeline m_blur_pipeline{};
        gpu::pipeline m_composite_pipeline{};

        // What this view's record() draws with, picked by prepare().
        gpu::render_target m_horizontal_target{};
        gpu::render_target m_vertical_target{};
        gpu::render_target m_scene_target{};
        gpu::bind_group m_horizontal_group{};
        gpu::bind_group m_vertical_group{};
        gpu::bind_group m_composite_group{};
        // The dynamic offsets of the horizontal and vertical params and of
        // the profile table, uploaded by prepare().
        std::array<uint32_t, 2> m_horizontal_offsets{};
        std::array<uint32_t, 2> m_vertical_offsets{};

        bool m_draws{false};
    };
} // namespace rendering_engine
