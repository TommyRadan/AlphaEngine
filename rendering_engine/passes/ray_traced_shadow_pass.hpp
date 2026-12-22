// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file ray_traced_shadow_pass.hpp
 * @brief The sun's shadow traced through the scene's acceleration structure,
 *        one ray per pixel, in place of the cascaded shadow maps' lookup.
 */

#pragma once

#include <array>
#include <cstdint>

#include <core/math/mat4.hpp>
#include <core/math/vec3.hpp>

#include <rendering_engine/gpu/handle.hpp>
#include <rendering_engine/passes/frame_resources.hpp>
#include <rendering_engine/passes/pass.hpp>

namespace rendering_engine
{
    /** @brief How far off its surface a shadow ray starts, along the surface's normal, per unit of view depth. */
    constexpr float ray_traced_shadow_normal_offset = 0.002f;

    /** @brief The least such offset, for surfaces near the camera. */
    constexpr float ray_traced_shadow_min_offset = 0.01f;

    /** @brief How far a shadow ray reaches toward the light. */
    constexpr float ray_traced_shadow_ray_length = 10000.0f;

    /** @brief Floats of the pass's parameter block (@c passes/ray_traced_shadows.hlsl): two mat4 and two vec4. */
    constexpr size_t ray_traced_shadow_param_floats = 16 + 16 + 4 + 4;

    /**
     * @brief The pass's parameter block: @p inverse_projection (clip to view
     *        space, as the depth was rasterised), @p view_to_world (the
     *        camera's world matrix), the unit direction toward the light,
     *        against @p light_direction (the way its light travels), with
     *        @p light_index, the light's index among the view's directional
     *        lights, and the ray's offsets and length.
     */
    std::array<float, ray_traced_shadow_param_floats>
    pack_ray_traced_shadow_params(const core::math::mat4& inverse_projection,
                                  const core::math::mat4& view_to_world,
                                  const core::math::vec3& light_direction,
                                  int light_index);

    /**
     * @brief The shadow-casting directional light's shadow, traced per pixel.
     *
     * Runs in the scene stage after the depth pre-pass and before the scene
     * pass, while the renderer runs ray-traced shadows
     * (@c graphics_settings::ray_traced_shadows on a device with
     * @c gpu::device_features::ray_query): the renderer builds the
     * ray-tracing scene (lighting/ray_tracing_scene.hpp) at the head of the
     * frame, publishes its top-level structure as
     * @ref frame_resources::ray_tracing_scene, and runs the pre-pass on every
     * view. One compute dispatch of 8x8 workgroups
     * (@c passes/ray_traced_shadows.hlsl) reconstructs each pixel's surface
     * from the pre-pass's depth and traces one ray from it toward the light;
     * the result, published as @ref frame_resources::ray_traced_shadows,
     * holds whether the surface sees the light, the view depth it was traced
     * at and the light's index. The scene pass binds it in its per-frame
     * group, and the lit materials (@c shaders/include/ray_traced_shadows.hlsli)
     * take it for the fragments at that depth lit by that light and the
     * cascades' term for every other (a transparent surface, one the
     * pre-pass skipped). The shadow is hard: one ray toward the light's
     * centre, where the cascades' filter softens their edge.
     *
     * The cascades are still rendered, for those fragments and for the
     * volumetric fog. The pass dispatches nothing, and publishes nothing,
     * without the ray-tracing scene, a camera, a shadow-casting directional
     * light or the pre-pass's depth; the lit materials then take the
     * cascades' term everywhere.
     *
     * Reads the scene depth in the view's convention: reversed, near 1 and
     * far 0 (view_depth.hpp).
     */
    struct ray_traced_shadow_pass : pass
    {
        explicit ray_traced_shadow_pass(gpu::device& device);
        ~ray_traced_shadow_pass() override;

        ray_traced_shadow_pass(const ray_traced_shadow_pass&) = delete;
        ray_traced_shadow_pass& operator=(const ray_traced_shadow_pass&) = delete;

        void prepare(const frame_context& ctx) override;

        void record(gpu::command_encoder& encoder, const frame_context& ctx) override;

        const char* name() const override
        {
            return builtin_passes::ray_traced_shadows;
        }

        void declare_io(pass_io_builder& io) const override
        {
            io.read(frame_resources::scene_depth, gpu::resource_state::shader_read);
            io.read_optional(frame_resources::depth_prepass);
            io.read_optional(frame_resources::ray_tracing_scene);
            io.write(frame_resources::ray_traced_shadows, gpu::resource_state::storage);
        }

    private:
        struct view_state;

        gpu::device* m_device{nullptr};
        gpu::shader_module m_shader{};
        gpu::bind_group_layout m_layout{};
        gpu::pipeline m_pipeline{};
        bool m_supported{false};

        bool m_runs{false};
        uint32_t m_params_offset{0};
        gpu::bind_group m_group{};
        uint32_t m_width{0};
        uint32_t m_height{0};
    };
} // namespace rendering_engine
