// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file distance_field_lighting.hpp
 * @brief Lighting from the global distance field, its device-free half:
 *        the cones its ambient occlusion traces, the soft shadow it marches
 *        toward the sun, and the parameter block of the kernel
 *        (@ref distance_field_lighting_pass), the CPU twins of
 *        @c shaders/passes/distance_field_lighting.hlsl.
 *
 * **Ambient occlusion.** From each surface, @ref distance_field_ao_cones
 * cones spread over the hemisphere about its normal: the normal itself and
 * the rest @ref distance_field_ao_cone_tilt from it, evenly around. Each
 * cone samples the field at @ref distance_field_ao_steps distances, doubling
 * from @ref distance_field_ao_first_step, past the reach of the screen-space
 * occlusion, and sees as much of the sky as the least over its steps of
 * @c distance / (t * aperture), each step's occlusion counted by a falloff
 * that shrinks with the step, @c 1 - i / steps
 * (@ref distance_field_cone_visibility): a surface that crosses the cone's
 * width near the surface closes it, one far along it only shades it. The
 * occlusion is the cones' mean visibility.
 *
 * **Soft shadows.** From each surface past the shadow maps' reach, a march
 * toward the light through the field: each step as long as the distance
 * there, the shadow the least of @c k * distance / t over the steps, so an
 * occluder that passes near the ray darkens it by how near it passes for
 * how far it lies, the penumbra widening with the distance to the occluder,
 * and a surface reached shadows it fully (@ref distance_field_soft_shadow,
 * after Quilez's "penumbra" estimate).
 */

#pragma once

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>

#include <core/export.hpp>
#include <core/math/mat4.hpp>
#include <core/math/vec3.hpp>

namespace rendering_engine
{
    /** @brief The cones the ambient occlusion traces from a surface. */
    inline constexpr uint32_t distance_field_ao_cones = 6;

    /**
     * @brief The angle from the normal of every cone but the one along it, in radians (45 degrees): with the
     *        cones' half angle, their edge stays above the surface they start from, so a flat surface is open.
     */
    inline constexpr float distance_field_ao_cone_tilt = 0.7853982f;

    /** @brief The tangent of each cone's half angle. */
    inline constexpr float distance_field_ao_aperture = 0.577f;

    /** @brief The distances a cone samples. */
    inline constexpr uint32_t distance_field_ao_steps = 5;

    /** @brief The first distance a cone samples, in world units; each next doubles it. */
    inline constexpr float distance_field_ao_first_step = 0.4f;

    /** @brief The penumbra's sharpness: the larger, the harder the soft shadow's edge. */
    inline constexpr float distance_field_shadow_softness = 8.0f;

    /** @brief The furthest a shadow march goes toward the light, in world units. */
    inline constexpr float distance_field_shadow_reach = 200.0f;

    /** @brief The most steps a shadow march takes. */
    inline constexpr uint32_t distance_field_shadow_steps = 64;

    /** @brief The distance at which a march counts as having reached a surface, in world units. */
    inline constexpr float distance_field_shadow_contact = 0.02f;

    /** @brief How much of step @p step's occlusion a cone counts: 1 at the first, less with each step. */
    ALPHA_API float distance_field_ao_falloff(uint32_t step) noexcept;

    /** @brief The distance @p step of a cone samples at. */
    ALPHA_API float distance_field_ao_step(uint32_t step) noexcept;

    /** @brief The direction of cone @p cone in the surface's frame, z its normal. */
    ALPHA_API core::math::vec3 distance_field_ao_cone(uint32_t cone) noexcept;

    /**
     * @brief How much of a cone sees past the surfaces around it, in
     *        [0, 1], given the field's distance at each of its steps.
     */
    ALPHA_API float
    distance_field_cone_visibility(const std::array<float, distance_field_ao_steps>& distances) noexcept;

    /**
     * @brief What a march reads of the field at a point: the distance, and
     *        whether it is the level's reach, which the field clamps every
     *        further distance to, so that only says the space is at least
     *        that open.
     */
    struct distance_field_sample
    {
        float distance{0.0f};
        bool capped{false};
    };

    /**
     * @brief The soft shadow, 1 lit and 0 shadowed, of the march from
     *        @p origin along @p toward (unit) through the field @p field
     *        (a callable taking a point and giving its
     *        @ref distance_field_sample), starting @p start along it. A
     *        capped sample moves the march on by its distance and darkens
     *        nothing.
     */
    template<typename Field>
    float distance_field_soft_shadow(const core::math::vec3& origin,
                                     const core::math::vec3& toward,
                                     float start,
                                     const Field& field)
    {
        float shadow = 1.0f;
        float t = start;
        for (uint32_t step = 0; step < distance_field_shadow_steps && t < distance_field_shadow_reach; ++step)
        {
            const distance_field_sample sample = field(origin + toward * t);
            if (sample.distance < distance_field_shadow_contact)
            {
                return 0.0f;
            }
            if (!sample.capped)
            {
                shadow = std::fmin(shadow, distance_field_shadow_softness * sample.distance / t);
            }
            t += sample.distance;
        }
        return std::fmax(shadow, 0.0f);
    }

    /** @brief Floats of the kernel's parameter block: two mat4 and two vec4. */
    inline constexpr std::size_t distance_field_lighting_param_floats = 16 + 16 + 4 + 4;

    /**
     * @brief The kernel's block: @p inverse_projection (clip to view, as the
     *        depth was rasterised), @p view_to_world, the way toward the
     *        shadowing light (the reverse of its @p light_direction) and its
     *        index, the view depth past which the field shadows
     *        (@p shadow_from: the shadow maps' reach), and whether the kernel
     *        writes the occlusion (@p occlusion) and the shadow (@p shadow).
     */
    ALPHA_API std::array<float, distance_field_lighting_param_floats>
    pack_distance_field_lighting_params(const core::math::mat4& inverse_projection,
                                        const core::math::mat4& view_to_world,
                                        const core::math::vec3& light_direction,
                                        int light_index,
                                        float shadow_from,
                                        bool occlusion,
                                        bool shadow);
} // namespace rendering_engine
