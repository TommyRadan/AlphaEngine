// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file hair_shading.hpp
 * @brief The hair shading model, the CPU twin of
 *        @c shaders/include/hair_shading.hlsli: Marschner's three lobes of
 *        a fibre and an approximation of the light scattered between
 *        fibres.
 *
 * A fibre is a tilted cylinder of tangent @c T. A direction's longitudinal
 * angle θ is its angle from the plane normal to the fibre (sin θ = T·ω),
 * and φ the angle between the light's and the viewer's projections onto
 * that plane. Each lobe @c p is the product of a longitudinal term
 * M_p(θi, θo) and an azimuthal term N_p(φ), after Marschner et al. and
 * Karis's real-time forms:
 *
 * - R, reflected off the cuticle: M a Gaussian in the half angle
 *   (θi + θo) / 2 of width β_R = roughness², shifted by the cuticle's tilt;
 *   N = F cos(φ / 2) / 4, F the Fresnel factor of a fibre of index
 *   @ref hair_ior.
 * - TT, transmitted through the fibre: β_TT = β_R / 2, N a lobe around
 *   φ = π, sin^{2k}(φ / 2) normalised, carrying (1 - F)² times the fibre's
 *   colour, the light one pass through it lets through.
 * - TRT, reflected inside it: β_TRT = 2 β_R, N the shape of R's, carrying
 *   (1 - F)² F times the colour squared.
 * - The multiple scattering among fibres: in a head of hair the light that
 *   enters a fibre goes on to the next, and comes out of the hair spread
 *   about it. A share, @ref hair_shading_params::multiple_scattering, of the
 *   light that enters the fibre (TT's, TRT's and what the lobes leave) is
 *   taken from TT and TRT and, times the colour again, spread evenly over the
 *   directions about the fibre.
 *
 * Each M integrates to at most 1 over θi and each N to at most its lobe's
 * attenuation over φ, and the attenuations of the four sum to at most 1 (F
 * is taken at the viewer's longitudinal angle, so it is the same for every
 * light direction), so no lobe, nor their sum, scatters more light than
 * reaches the fibre: unit-tested by integrating @ref hair_scattering over
 * the sphere of light directions.
 */

#pragma once

#include <core/export.hpp>
#include <core/math/vec3.hpp>

namespace rendering_engine
{
    /** @brief The index of refraction of a hair fibre. */
    inline constexpr float hair_ior = 1.55f;

    /** @brief Lower bound of @ref hair_shading_params::roughness, which keeps the lobes from narrowing to a line. */
    inline constexpr float hair_min_roughness = 0.15f;

    /** @brief How a hair's fibres scatter light. */
    struct hair_shading_params
    {
        /** @brief The fibres' colour in linear light: what one pass through a fibre lets through. */
        core::math::vec3 color{0.30f, 0.18f, 0.10f};
        /** @brief The longitudinal roughness, in [@ref hair_min_roughness, 1]; the lobes' widths follow its square. */
        float roughness{0.35f};
        /** @brief The tilt of the cuticle's scales, in radians, which shifts the lobes along the fibre. */
        float cuticle_tilt{0.05f};
        /**
         * @brief The share, in [0, 1], of the light entering a fibre that scatters on among the fibres and comes
         *        out spread about it, rather than leaving through TT and TRT.
         */
        float multiple_scattering{0.7f};
    };

    /** @brief The light each lobe scatters toward the viewer per unit of light arriving from one direction. */
    struct hair_lobes
    {
        core::math::vec3 r{};
        core::math::vec3 tt{};
        core::math::vec3 trt{};
        core::math::vec3 multiple{};

        core::math::vec3 total() const noexcept
        {
            return r + tt + trt + multiple;
        }
    };

    /**
     * @brief The light the fibre of @p tangent scatters toward @p to_viewer per unit of radiance arriving from
     *        @p to_light, through each lobe, the fibre's projected cosine (cos θi) included.
     *
     * Integrated over every @p to_light on the sphere, each lobe is the share of the light reaching the fibre it
     * scatters toward the viewer. The three directions need not be normalised.
     */
    ALPHA_API hair_lobes hair_scattering(const hair_shading_params& params,
                                         const core::math::vec3& tangent,
                                         const core::math::vec3& to_viewer,
                                         const core::math::vec3& to_light);

    /**
     * @brief The share of a uniform light the fibres scatter toward a viewer at longitudinal angle
     *        asin(@p sin_viewer): the four lobes' attenuations, which the hair is lit by from the ambient light.
     */
    ALPHA_API core::math::vec3 hair_ambient_albedo(const hair_shading_params& params, float sin_viewer);
} // namespace rendering_engine
