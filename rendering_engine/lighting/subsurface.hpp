// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file subsurface.hpp
 * @brief Pre-integrated subsurface scattering: the CPU twin of shaders/include/subsurface.hlsli.
 *
 * After Penner and Borshukov ("Pre-Integrated Skin Shading", 2011): light entering a curved surface leaves it some
 * way off, so a light's diffuse term is the clamped cosine spread over the surface by the scattering profile, a
 * Gaussian of the distance each channel travels. Over a surface of curvature @c k a distance @c d is an angle
 * <tt>d * k</tt>, by which the profile spreads the cosine around the terminator. The shader evaluates the spread
 * cosine in closed form; these functions compute what it does, sample for sample, so the unit tests check it against
 * a numerical integration of the profile over the surface without a GPU.
 */

#pragma once

#include <core/math/vec3.hpp>

namespace rendering_engine
{
    /** @brief The widest spread, in radians, a channel is drawn with (@c AE_SUBSURFACE_MAX_SPREAD). */
    inline constexpr float subsurface_max_spread = 1.0f;

    /** @brief The narrowest spread, in radians, a channel is drawn with (@c AE_SUBSURFACE_MIN_SPREAD). */
    inline constexpr float subsurface_min_spread = 1e-3f;

    /**
     * @brief The spread of each channel, in radians: @p radius (world units) scaled by @p color (the distance each
     *        channel scatters, as a fraction of the radius), over a surface of @p curvature (1 / its radius), held to
     *        @ref subsurface_min_spread to @ref subsurface_max_spread.
     */
    core::math::vec3 subsurface_spread(const core::math::vec3& color, float radius, float curvature) noexcept;

    /**
     * @brief The clamped cosine @c max(N.L, 0) spread by a Gaussian of @p spread radians around the terminator, as
     *        the shader's closed form computes it: with @c u the angle of the light above the terminator,
     *        <tt>e^(-s^2/2) (sin u Phi(u/s) + s phi(u/s) cos u)</tt>.
     */
    float subsurface_diffuse(float n_dot_l, float spread) noexcept;

    /**
     * @brief The same spread cosine by numerical integration of the Gaussian around the surface's circle, the
     *        reference @ref subsurface_diffuse is tested against.
     */
    float subsurface_diffuse_reference(float n_dot_l, float spread) noexcept;

    /**
     * @brief A shadow's penumbra widened per channel: @p shadow (0 to 1) raised to <tt>1 / (1 + color)</tt>, so the
     *        channels that scatter farthest reach farthest into the shadow.
     */
    core::math::vec3 subsurface_shadow(float shadow, const core::math::vec3& color) noexcept;

    /**
     * @brief The shadow the scattered light takes at @p n_dot_l: @p shadow lifted towards 1 across the band of the
     *        terminator the widest channel of @p spread covers, where the surface shades itself, which the spread
     *        already integrates.
     */
    float subsurface_terminator_shadow(float shadow, float n_dot_l, const core::math::vec3& spread) noexcept;
} // namespace rendering_engine
