// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file ray_traced_reflections.hpp
 * @brief The ray-traced reflections' device-free half: the rays' GGX
 *        sampling, the roughness cutoff and the denoiser's weights, the CPU
 *        twins of @c shaders/include/ray_traced_reflection_common.hlsli,
 *        and the parameter blocks of the pass's kernels
 *        (@ref ray_traced_reflection_pass).
 *
 * **The rays.** Each pixel of the surface target (passes/surface_target.hpp)
 * whose roughness is below the cutoff traces one ray a frame: a half vector
 * drawn from the GGX distribution of its roughness's alpha (the square of
 * the perceptual roughness) among the normals the eye sees, after Heitz,
 * "Sampling the GGX Distribution of Visible Normals" (2018)
 * (@ref sample_ggx_visible_normal), the view direction reflected about it.
 *
 * **The cutoff.** A surface reflects the trace fully below
 * @c cutoff - @ref ray_traced_reflection_fade, not at all at or past the
 * cutoff, and linearly between (@ref ray_traced_reflection_weight), where
 * the probes and the environment take over as they do for every rougher
 * surface.
 *
 * **The denoiser.** A frame's rays are accumulated over the frames before
 * it: each pixel reprojected into the previous frame by the camera's
 * motion, its history kept where the previous frame saw a surface at the
 * same view depth (@ref ray_traced_reflection_history_kept) and blended in
 * by @ref ray_traced_reflection_temporal_weight, which gives each of the
 * last @ref ray_traced_reflection_max_history frames an equal share; then a
 * spatial filter averages a pixel's neighbours by
 * @ref ray_traced_reflection_spatial_weight: a Gaussian of their distance
 * times how close their view depth, their normal and their roughness are
 * to the pixel's.
 */

#pragma once

#include <array>
#include <cstdint>

#include <core/export.hpp>
#include <core/math/mat4.hpp>
#include <core/math/vec2.hpp>
#include <core/math/vec3.hpp>

namespace rendering_engine
{
    /** @brief The perceptual roughness at and past which no surface reflects the trace. */
    inline constexpr float ray_traced_reflection_cutoff = 0.6f;

    /** @brief The band of roughness below the cutoff over which the trace fades out. */
    inline constexpr float ray_traced_reflection_fade = 0.1f;

    /** @brief The frames the temporal accumulation averages at most. */
    inline constexpr uint32_t ray_traced_reflection_max_history = 16;

    /** @brief The relative view-depth difference past which a pixel's history is dropped. */
    inline constexpr float ray_traced_reflection_depth_tolerance = 0.05f;

    /** @brief How far a reflection ray reaches, and a shadow ray from its hit. */
    inline constexpr float ray_traced_reflection_ray_length = 1000.0f;

    /** @brief How far off its surface a ray starts, per unit of view depth, and at least. */
    inline constexpr float ray_traced_reflection_normal_offset = 0.002f;
    inline constexpr float ray_traced_reflection_min_offset = 0.01f;

    /** @brief The most of the frame's lights a hit is lit by. */
    inline constexpr uint32_t max_ray_traced_reflection_lights = 32;

    /**
     * @brief How much of the trace a surface of perceptual @p roughness takes:
     *        1 below @p cutoff - @ref ray_traced_reflection_fade, 0 at or past
     *        @p cutoff, linear between.
     */
    ALPHA_API float ray_traced_reflection_weight(float roughness, float cutoff = ray_traced_reflection_cutoff);

    /**
     * @brief A visible normal of the GGX distribution of @p alpha (the square
     *        of the perceptual roughness) seen from @p view (unit, in the
     *        surface's frame, z its normal), for two uniform numbers @p u in
     *        [0, 1): a unit half vector in the same frame, on the side of z.
     */
    ALPHA_API core::math::vec3
    sample_ggx_visible_normal(const core::math::vec3& view, float alpha, const core::math::vec2& u);

    /** @brief @p view (unit, toward the eye) reflected about @p half (unit): the ray's direction. */
    ALPHA_API core::math::vec3 reflect_about(const core::math::vec3& view, const core::math::vec3& half);

    /**
     * @brief The share of the current frame in a pixel's accumulation when
     *        its history holds @p history_frames frames: 1 / (frames + 1), at
     *        least 1 / @ref ray_traced_reflection_max_history.
     */
    ALPHA_API float ray_traced_reflection_temporal_weight(uint32_t history_frames);

    /**
     * @brief Whether a pixel at @p view_depth keeps the history of the
     *        previous frame's surface at @p previous_depth (0 for none): the
     *        two within @ref ray_traced_reflection_depth_tolerance of the
     *        pixel's depth.
     */
    ALPHA_API bool ray_traced_reflection_history_kept(float view_depth, float previous_depth);

    /** @brief What the spatial filter weighs a neighbour by. */
    struct reflection_sample
    {
        float view_depth{0.0f};
        core::math::vec3 normal{0.0f, 0.0f, 1.0f};
        float roughness{0.0f};
    };

    /**
     * @brief The spatial filter's weight of @p neighbour, @p distance pixels
     *        from @p centre: a Gaussian of the distance times
     *        @c exp(-|dz| / (0.05 z)), @c max(dot(n, n'), 0)^32 and
     *        @c exp(-|droughness| / 0.1); 0 for a neighbour with no surface
     *        (a view depth of 0).
     */
    ALPHA_API float ray_traced_reflection_spatial_weight(const reflection_sample& centre,
                                                         const reflection_sample& neighbour,
                                                         float distance);

    /** @brief Floats of the trace's parameter block: two mat4 and five vec4. */
    inline constexpr size_t ray_traced_reflection_param_floats = 16 + 16 + 5 * 4;

    /**
     * @brief The trace's parameter block (@c passes/ray_traced_reflections.hlsl):
     *        @p inverse_projection (clip to view space, as the depth was
     *        rasterised), @p view_to_world, the camera's world position, the
     *        frame's @p seed, the light count, the cutoff, the ray's offsets
     *        and length, the ambient light a hit takes (@p ambient, the sum of
     *        the frame's ambient lights) and whether it also takes the
     *        environment's irradiance (@p environment).
     */
    ALPHA_API std::array<float, ray_traced_reflection_param_floats>
    pack_ray_traced_reflection_params(const core::math::mat4& inverse_projection,
                                      const core::math::mat4& view_to_world,
                                      uint32_t seed,
                                      uint32_t light_count,
                                      const core::math::vec3& ambient,
                                      bool environment);

    /** @brief Floats of the temporal kernel's parameter block: two mat4 and two vec4. */
    inline constexpr size_t ray_traced_reflection_temporal_floats = 16 + 16 + 4 + 4;

    /**
     * @brief The temporal kernel's block: @p inverse_view_projection (clip to
     *        world, as the depth was rasterised), @p previous_view_projection
     *        (world to the previous frame's clip), the depth row of @p view
     *        (world to view), negated, and whether the history may be read at
     *        all (@p history).
     */
    ALPHA_API std::array<float, ray_traced_reflection_temporal_floats>
    pack_ray_traced_reflection_temporal_params(const core::math::mat4& inverse_view_projection,
                                               const core::math::mat4& previous_view_projection,
                                               const core::math::mat4& view,
                                               bool history);
} // namespace rendering_engine
