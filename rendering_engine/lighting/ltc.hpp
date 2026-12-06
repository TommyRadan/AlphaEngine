// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file ltc.hpp
 * @brief Area light shading through linearly transformed cosines (LTC): the
 *        CPU twin of shaders/include/area_lights.hlsli.
 *
 * Heitz, Dupuy, Hill and Neubelt ("Real-Time Polygonal-Light Shading with
 * Linearly Transformed Cosines", 2016) fit the GGX lobe, per view angle and
 * roughness, by a clamped cosine distribution transformed by a 3x3 matrix;
 * the lobe's integral over a polygonal light is then the clamped cosine's
 * integral over the polygon transformed back, which has a closed form: the
 * sum over its edges, clipped to the upper hemisphere, of each edge's
 * angle times the z of their normal, over 2 pi. The engine's tables of
 * those matrices (ltc_tables.hpp) are fitted by scripts/fit_ltc.py to the
 * BRDF its lit materials use for punctual lights (brdf.hlsli).
 *
 * These functions are what the shader computes, sample for sample, so the
 * unit tests check the shading against a direct numerical integration of
 * the BRDF over the light without a GPU.
 */

#pragma once

#include <array>
#include <cstdint>

#include <core/export.hpp>
#include <core/math/vec2.hpp>
#include <core/math/vec3.hpp>
#include <core/math/vec4.hpp>

namespace rendering_engine
{
    /** @brief One cell of the LTC tables, as the shader samples them. */
    struct ltc_cell
    {
        /** @brief The inverse transform (m00, m02, m20, m22) of [[m00, 0, m02], [0, 1, 0], [m20, 0, m22]]. */
        core::math::vec4 inverse{1.0f, 0.0f, 0.0f, 1.0f};
        /** @brief The lobe's integral without Fresnel (x) and weighted by (1 - V.H)^5 (y). */
        core::math::vec2 magnitude{1.0f, 0.0f};
    };

    /**
     * @brief The tables bilinearly sampled at @p roughness and @p n_dot_v, as
     *        the shader samples them: the cell coordinates (roughness,
     *        sqrt(1 - N.V)) scaled onto the texel centres of the 64 x 64
     *        tables.
     */
    ALPHA_API ltc_cell sample_ltc_tables(float roughness, float n_dot_v);

    /**
     * @brief The integral, over the polygon @p corners (in order, either
     *        winding), of the clamped cosine distribution transformed by the
     *        inverse of @p inverse, seen from @p position with normal
     *        @p normal and view @p view: the LTC's integral over the light,
     *        or with the identity the polygon's form factor (its diffuse
     *        integral). Signed by the polygon's winding as seen from
     *        @p position; @p two_sided takes its magnitude.
     */
    ALPHA_API float integrate_ltc_polygon(const core::math::vec3& position,
                                          const core::math::vec3& normal,
                                          const core::math::vec3& view,
                                          const core::math::vec4& inverse,
                                          const std::array<core::math::vec3, 4>& corners);

    /** @brief A rectangle light: its centre, half-extent axes and sidedness. */
    struct ltc_rect
    {
        core::math::vec3 center{0.0f, 0.0f, 0.0f};
        /** @brief Half the rectangle's width along its first axis, and half its height along the second. */
        core::math::vec3 half_x{0.5f, 0.0f, 0.0f};
        core::math::vec3 half_y{0.0f, 0.5f, 0.0f};
        /** @brief Emits from both faces; otherwise only along cross(half_x, half_y). */
        bool two_sided{false};
    };

    /** @brief A rectangle's corners, in order, counter-clockwise about its emitting normal. */
    ALPHA_API std::array<core::math::vec3, 4> rect_corners(const ltc_rect& rect);

    /** @brief What one rectangle light gives a surface point, per unit of the light's radiance. */
    struct ltc_shading
    {
        /** @brief The diffuse integral: the light's form factor, which the albedo multiplies. */
        float diffuse{0.0f};
        /** @brief The specular integral without Fresnel, and weighted by Schlick's (1 - V.H)^5. */
        float specular{0.0f};
        float specular_fresnel{0.0f};
    };

    /**
     * @brief The diffuse and specular integrals @p rect gives the point
     *        @p position with normal @p normal, seen along @p view (from the
     *        point toward the eye) on a surface of @p roughness: the
     *        specular one with Schlick's Fresnel for F0 is
     *        F0 * specular + (1 - F0) * specular_fresnel. Nothing reaches a
     *        point behind a one-sided light.
     */
    ALPHA_API ltc_shading shade_rect_light(const core::math::vec3& position,
                                           const core::math::vec3& normal,
                                           const core::math::vec3& view,
                                           float roughness,
                                           const ltc_rect& rect);

    /**
     * @brief The same integrals computed directly: the engine's GGX BRDF
     *        (brdf.hlsli, without Fresnel, and with Schlick's (1 - V.H)^5
     *        weight) and the clamped cosine times the light's emitting
     *        cosine over the squared distance, summed over a grid of
     *        @p steps x @p steps points across the rectangle. The reference
     *        the LTC shading is tested against.
     */
    ALPHA_API ltc_shading integrate_rect_light(const core::math::vec3& position,
                                               const core::math::vec3& normal,
                                               const core::math::vec3& view,
                                               float roughness,
                                               const ltc_rect& rect,
                                               uint32_t steps);
} // namespace rendering_engine
