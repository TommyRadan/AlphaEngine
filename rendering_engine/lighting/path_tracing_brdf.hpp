// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file path_tracing_brdf.hpp
 * @brief The standard material's scattering as the reference path tracer
 *        shades a hit with it: its evaluation, its sampling and its
 *        probability density, the CPU twin of
 *        @c shaders/include/path_tracing_brdf.hlsli, device-free and
 *        unit-tested.
 *
 * Everything is in the hit's shading frame, the normal along +Z, with
 * @c v the unit direction toward the viewer (above the surface) and @c l
 * the unit direction toward the light. The layers, from the top:
 *
 * - a clear coat, a dielectric of index 1.5 (F0 0.04, f90 1) with a GGX
 *   lobe of its own roughness, @c clearcoat of it; what it does not
 *   reflect, on the way in and on the way out, reaches the layers below,
 *   @c (1 - clearcoat F(n.v)) (1 - clearcoat F(n.l));
 * - a sheen, the Charlie distribution with Neubelt's visibility, as
 *   @c shaders/include/sheen.hlsli draws it, its colour
 *   @c sheen_color, taking the largest of its channels from what lies
 *   below;
 * - the base: a GGX specular lobe whose Fresnel runs from F0 to f90 (a
 *   metal's F0 is its base colour and f90 1; a dielectric's are
 *   @c dielectric_f0 and 1, both scaled by @c specular_weight), under it a
 *   Lambertian diffuse lobe of what the specular leaves on the way in and
 *   out, @c (1 - F(n.v)) (1 - F(n.l)), and of a dielectric @c transmission
 *   of what the specular does not reflect, @c (1 - F(v.h)), passing through
 *   a thin wall instead, along the specular lobe mirrored through the
 *   surface (@c l below the surface).
 *
 * The specular lobes are GGX with the height-correlated Smith masking and
 * shadowing, sampled by their distribution of visible normals (Heitz 2018);
 * the diffuse and sheen lobes are sampled by the cosine. A lobe is picked
 * with a probability from its estimated weight seen from @c v, and the
 * density of a direction is the mix of every lobe's, so one sample is
 * weighted as multiple importance sampling's balance heuristic over the
 * lobes would weight it. Every term is symmetric in @c v and @c l, so the
 * reflection is reciprocal, and no layer passes on more than it takes in,
 * so the surface reflects at most what reaches it.
 *
 * The rasterised material's direct lighting (@c shaders/include/brdf.hlsli)
 * uses Schlick's remap of the Smith term instead, which is close to these
 * lobes but neither reciprocal nor energy-conserving; this is the reference
 * it is held to.
 */

#pragma once

#include <core/export.hpp>
#include <core/math/vec3.hpp>

namespace rendering_engine
{
    /** @brief What the path tracer reads of a standard material at a hit, the textures already applied. */
    struct path_tracing_material
    {
        /** @brief Linear base colour: the diffuse albedo, or a metal's F0. */
        core::math::vec3 base_color{1.0f};
        float metalness{0.0f};
        /** @brief Perceptual roughness; the lobes are drawn at least @ref path_tracing_min_roughness. */
        float roughness{0.5f};
        /** @brief The dielectric part's reflectance at normal incidence, from its index and specular colour. */
        core::math::vec3 dielectric_f0{0.04f};
        /** @brief Scales the dielectric specular, F0 and f90 alike (KHR_materials_specular's factor). */
        float specular_weight{1.0f};
        float clearcoat{0.0f};
        float clearcoat_roughness{0.0f};
        /** @brief Linear sheen colour, black for none. */
        core::math::vec3 sheen_color{0.0f};
        float sheen_roughness{0.0f};
        /** @brief How much of what the dielectric does not reflect passes through it, 0 to 1. */
        float transmission{0.0f};
    };

    /** @brief A direction the scattering was sampled toward, with its weight and density. */
    struct path_tracing_sample
    {
        /** @brief The unit direction toward the light, in the shading frame. */
        core::math::vec3 direction{};
        /** @brief The scattering times the cosine over the density: what the sample's radiance is multiplied by. */
        core::math::vec3 weight{};
        /** @brief The density of @ref direction over solid angle; 0 for no sample. */
        float pdf{0.0f};
    };

    /** @brief The least perceptual roughness a lobe is drawn at: below it GGX is too sharp for a float's precision. */
    inline constexpr float path_tracing_min_roughness = 0.02f;

    /**
     * @brief The material's scattering from @p l toward @p v, times the
     *        cosine of @p l to the normal, @c |l.z|: what one unit of
     *        radiance from @p l leaves toward @p v. Zero for a @p v below
     *        the surface.
     */
    ALPHA_API core::math::vec3 path_tracing_bsdf(const path_tracing_material& material,
                                                 const core::math::vec3& v,
                                                 const core::math::vec3& l) noexcept;

    /** @brief The density, over solid angle, of @ref sample_path_tracing_bsdf picking @p l seen from @p v. */
    ALPHA_API float path_tracing_pdf(const path_tracing_material& material,
                                     const core::math::vec3& v,
                                     const core::math::vec3& l) noexcept;

    /**
     * @brief A direction sampled from the material's scattering seen from
     *        @p v, from three uniform numbers in [0, 1): @p lobe picks the
     *        lobe, @p u1 and @p u2 the direction. A sample with a pdf of 0
     *        found no direction (it fell below the surface).
     */
    ALPHA_API path_tracing_sample sample_path_tracing_bsdf(
        const path_tracing_material& material, const core::math::vec3& v, float lobe, float u1, float u2) noexcept;
} // namespace rendering_engine
