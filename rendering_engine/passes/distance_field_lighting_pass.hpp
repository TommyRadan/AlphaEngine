// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file distance_field_lighting_pass.hpp
 * @brief Ambient occlusion and the sun's soft shadow from the global
 *        distance field.
 */

#pragma once

#include <cstdint>

#include <rendering_engine/gpu/handle.hpp>
#include <rendering_engine/passes/distance_field_lighting.hpp>
#include <rendering_engine/passes/frame_resources.hpp>
#include <rendering_engine/passes/pass.hpp>

namespace rendering_engine
{
    /**
     * @brief Lighting from the global distance field
     *        (lighting/global_distance_field_volume.hpp), for the lit
     *        materials to take through the textures they already read.
     *
     * Runs in the scene stage after the screen-space ambient occlusion and
     * the ray-traced shadows and before the scene pass, while the renderer
     * runs the global distance field and @c graphics_settings::distance_field_ao
     * or @c distance_field_shadows is on; the depth pre-pass then runs on
     * every view. One compute dispatch of 8x8 workgroups over the pre-pass's
     * depth (@c shaders/passes/distance_field_lighting.hlsl, the maths in
     * passes/distance_field_lighting.hpp):
     *
     * - the **ambient occlusion** of the cones each surface traces through
     *   the field, past the screen-space occlusion's reach, times the
     *   screen-space occlusion where it holds the same surface, published
     *   again as @ref frame_resources::ambient_occlusion in its layout, so
     *   the lit materials darken their ambient and image-based light by both;
     * - the **sun's soft shadow** beyond the shadow maps' reach (the
     *   cascades' @c shadow_settings::distance), marched toward the
     *   shadow-casting directional light, published as
     *   @ref frame_resources::ray_traced_shadows in its layout, which the lit
     *   materials take in place of the cascades for the fragments it holds
     *   (nearer pixels hold a view depth no fragment has, and keep the
     *   cascades). A frame whose ray-traced shadow pass ran keeps its shadow.
     *
     * The pass dispatches nothing without the field, a camera or the
     * pre-pass's depth, and leaves the shadow out without a shadow-casting
     * directional light.
     *
     * Reads the scene depth in the view's convention: reversed, near 1 and
     * far 0 (view_depth.hpp).
     */
    struct distance_field_lighting_pass : pass
    {
        /**
         * @brief A pass on @p device that writes the occlusion (@p occlusion)
         *        and the shadow past @p shadow_from of view depth (@p shadow).
         */
        distance_field_lighting_pass(gpu::device& device, float shadow_from, bool occlusion, bool shadow);
        ~distance_field_lighting_pass() override;

        distance_field_lighting_pass(const distance_field_lighting_pass&) = delete;
        distance_field_lighting_pass& operator=(const distance_field_lighting_pass&) = delete;

        void prepare(const frame_context& ctx) override;
        void record(gpu::command_encoder& encoder, const frame_context& ctx) override;

        const char* name() const override
        {
            return builtin_passes::distance_field_lighting;
        }

        void declare_io(pass_io_builder& io) const override
        {
            io.read(frame_resources::scene_depth, gpu::resource_state::shader_read);
            io.read_optional(frame_resources::depth_prepass);
            io.read_optional(frame_resources::global_distance_field);
            io.read_optional(frame_resources::ambient_occlusion, gpu::resource_state::shader_read);
            io.read_optional(frame_resources::ray_traced_shadows);
            io.write(frame_resources::ambient_occlusion, gpu::resource_state::storage);
            io.write(frame_resources::ray_traced_shadows, gpu::resource_state::storage);
        }

    private:
        struct view_state;

        gpu::device* m_device{nullptr};
        float m_shadow_from{0.0f};
        bool m_occlusion{false};
        bool m_shadow{false};
        gpu::shader_module m_shader{};
        gpu::bind_group_layout m_layout{};
        gpu::pipeline m_pipeline{};
        // A texel of no screen-space occlusion, read while that pass does
        // not run.
        gpu::texture m_no_occlusion{};
        bool m_supported{false};

        bool m_runs{false};
        uint32_t m_offset{0};
        gpu::bind_group m_group{};
        uint32_t m_width{0};
        uint32_t m_height{0};
    };
} // namespace rendering_engine
