// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file translucent_shadow.hpp
 * @brief The maths of the shadows transparent surfaces cast
 *        (@ref translucent_shadow_mode), mirrored by
 *        shaders/include/translucent_shadow.hlsli, the casters' stages and
 *        the receivers' lookup in shaders/include/shadows.hlsli.
 *
 * Device-free so it is unit-testable. A @c dithered caster covers a
 * shadow-map texel only where its opacity exceeds the texel's threshold
 * (@ref translucent_shadow_dither_threshold), which spreads evenly over
 * [0, 1) across every few texels, so the receivers' filter averages the
 * covered share, the opacity, into a shadow as dark as the surface is
 * opaque. A @c colored caster writes no depth: the directional light's
 * shadow pass draws it into a transmittance map beside each cascade, a
 * texel per two of the cascade's a side, as the light it lets through
 * (@ref translucent_shadow_transmittance) and its depth, and the map's
 * blend keeps the least of each over every caster drawn there
 * (@ref translucent_shadow_combine); a receiver behind that depth takes
 * the light filtered by it (@ref translucent_shadow_tint).
 */

#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

#include <core/math/vec3.hpp>
#include <rendering_engine/gpu/types.hpp>

namespace rendering_engine
{
    /** @brief The format of the transmittance map: the light let through in rgb, the nearest caster's depth in a. */
    inline constexpr gpu::texture_format translucent_shadow_format = gpu::texture_format::rgba16_float;

    /** @brief How many of a cascade's texels a side one texel of its transmittance map spans. */
    inline constexpr uint32_t translucent_shadow_downscale = 2;

    /**
     * @brief The least receiver bias, in light-space depth, between a
     *        receiver and the transmittance map's depth: above the map's
     *        half-float precision of the depth, so a coloured surface
     *        never filters its own light.
     */
    inline constexpr float translucent_shadow_min_bias = 1e-3f;

    /**
     * @brief The opacity a dithered caster must exceed to cover the
     *        shadow-map texel at (@p x, @p y): interleaved gradient noise
     *        (Jimenez 2014), in [0, 1).
     */
    inline float translucent_shadow_dither_threshold(uint32_t x, uint32_t y) noexcept
    {
        const float mixed = 0.06711056f * static_cast<float>(x) + 0.00583715f * static_cast<float>(y);
        const float scaled = 52.9829189f * (mixed - std::floor(mixed));
        return scaled - std::floor(scaled);
    }

    /** @brief Whether a dithered caster of @p opacity covers the shadow-map texel at (@p x, @p y). */
    inline bool translucent_shadow_covers(float opacity, uint32_t x, uint32_t y) noexcept
    {
        return opacity > translucent_shadow_dither_threshold(x, y);
    }

    /**
     * @brief The light a coloured caster of @p color and @p opacity lets
     *        through, per channel: all of it where it is clear, its colour
     *        where it is opaque, blended between by its opacity.
     */
    inline core::math::vec3 translucent_shadow_transmittance(const core::math::vec3& color, float opacity) noexcept
    {
        const float a = std::clamp(opacity, 0.0f, 1.0f);
        const auto channel = [a](float c) { return 1.0f + a * (std::clamp(c, 0.0f, 1.0f) - 1.0f); };
        return core::math::vec3{channel(color.x), channel(color.y), channel(color.z)};
    }

    /** @brief One texel of the transmittance map, as it is cleared: all the light through, no caster. */
    struct translucent_shadow_texel
    {
        core::math::vec3 transmittance{1.0f, 1.0f, 1.0f};
        float depth{1.0f};
    };

    /**
     * @brief @p texel with a coloured caster that lets @p transmittance
     *        through at light-space @p depth drawn into it, as the map's
     *        blend (the least of each channel) makes it: the order the
     *        casters are drawn in does not matter.
     */
    inline translucent_shadow_texel translucent_shadow_combine(translucent_shadow_texel texel,
                                                               const core::math::vec3& transmittance,
                                                               float depth) noexcept
    {
        texel.transmittance = core::math::vec3{std::min(texel.transmittance.x, transmittance.x),
                                               std::min(texel.transmittance.y, transmittance.y),
                                               std::min(texel.transmittance.z, transmittance.z)};
        texel.depth = std::min(texel.depth, depth);
        return texel;
    }

    /**
     * @brief What a receiver at light-space @p receiver_depth takes of the
     *        light through @p texel: its transmittance where the receiver
     *        lies past the nearest caster by more than @p bias (at least
     *        @ref translucent_shadow_min_bias), all of it otherwise.
     */
    inline core::math::vec3
    translucent_shadow_tint(const translucent_shadow_texel& texel, float receiver_depth, float bias) noexcept
    {
        const float reference = receiver_depth - std::max(bias, translucent_shadow_min_bias);
        return reference > texel.depth ? texel.transmittance : core::math::vec3{1.0f, 1.0f, 1.0f};
    }
} // namespace rendering_engine
