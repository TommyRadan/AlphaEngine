// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file order_independent_transparency.hpp
 * @brief The maths of weighted blended order-independent transparency
 *        (McGuire and Bavoil 2013), mirrored by
 *        shaders/include/order_independent.hlsli and
 *        shaders/passes/order_independent_composite.hlsl.
 *
 * Device-free so it is unit-testable. Every transparent surface of a
 * material that blends order-independently
 * (@ref material_params::order_independent) adds its colour, premultiplied by
 * its opacity and scaled by @ref order_independent_weight, and the weighted
 * opacity to an accumulation target, and its optical depth, the negated
 * logarithm of its transparency, to an optical depth target
 * (@ref order_independent_accumulate, which the pipeline's blend state does on
 * the GPU); the composite then lays the weighted average of the colours over
 * the scene, covering it by one minus the product of the transparencies, the
 * exponential of the summed optical depth (@ref order_independent_composite).
 * The paper multiplies a revealage target by each transparency instead, which
 * needs a blend state of its own; summing the optical depth lets both targets
 * blend alike, so it needs no independent blending, which not every device
 * has or honours. Both sums commute, so the result does not depend on the
 * order the surfaces were drawn in, and it equals ordinary back-to-front
 * blending for one surface and for surfaces of one colour.
 */

#pragma once

#include <algorithm>
#include <cmath>

#include <core/math/vec3.hpp>
#include <core/math/vec4.hpp>

namespace rendering_engine
{
    /// @brief The bounds of the weight's depth term (see @ref order_independent_weight).
    inline constexpr float order_independent_min_weight = 1e-2f;
    inline constexpr float order_independent_max_weight = 3e2f;

    /// @brief The least transparency a surface's optical depth stands for, so
    ///        that an opaque surface's is finite: it leaves this fraction of
    ///        what lies behind it.
    inline constexpr float order_independent_min_transparency = 1e-4f;

    /**
     * @brief The weight of a surface of opacity @p alpha at @p view_depth
     *        world units in front of the camera.
     *
     * The paper's depth term (its equation 7), which falls with the square
     * of the depth near the camera and its sixth power far away, bounded by
     * @ref order_independent_min_weight and @ref order_independent_max_weight
     * so that neither a distant surface vanishes below the targets' half-float
     * precision nor a few bright, near ones overflow it, times the opacity:
     * the nearer and the more opaque of two overlapping surfaces dominate
     * their blend.
     */
    inline float order_independent_weight(float alpha, float view_depth) noexcept
    {
        const float near_term = view_depth / 5.0f;
        const float far_term = view_depth / 200.0f;
        const float far_cubed = far_term * far_term * far_term;
        const float depth_weight = 10.0f / (1e-5f + near_term * near_term + far_cubed * far_cubed);
        return alpha * std::clamp(depth_weight, order_independent_min_weight, order_independent_max_weight);
    }

    /// @brief One pixel of the two targets: the accumulation and the optical depth, as they are cleared.
    struct order_independent_pixel
    {
        core::math::vec4 accumulation{0.0f, 0.0f, 0.0f, 0.0f};
        float optical_depth{0.0f};
    };

    /// @brief The optical depth of a surface of opacity @p alpha: the negated logarithm of its transparency.
    inline float order_independent_optical_depth(float alpha) noexcept
    {
        return -std::log(std::max(1.0f - std::clamp(alpha, 0.0f, 1.0f), order_independent_min_transparency));
    }

    /// @brief The product of the transparencies of the surfaces drawn into @p pixel.
    inline float order_independent_transparency(const order_independent_pixel& pixel) noexcept
    {
        return std::exp(-pixel.optical_depth);
    }

    /**
     * @brief @p pixel with a surface of @p color and opacity @p alpha at
     *        @p view_depth drawn into it, as the shader's output and the
     *        targets' blend state make it.
     */
    inline order_independent_pixel order_independent_accumulate(order_independent_pixel pixel,
                                                                const core::math::vec3& color,
                                                                float alpha,
                                                                float view_depth) noexcept
    {
        const float opacity = std::clamp(alpha, 0.0f, 1.0f);
        const float weight = order_independent_weight(opacity, view_depth);
        pixel.accumulation = pixel.accumulation + core::math::vec4{color * opacity, opacity} * weight;
        pixel.optical_depth += order_independent_optical_depth(opacity);
        return pixel;
    }

    /**
     * @brief The colour the composite leaves where @p pixel lies over
     *        @p background: the weighted average of the surfaces' colours,
     *        covering the background by one minus the product of their
     *        transparencies. A pixel no surface covered leaves the background
     *        as it was.
     */
    inline core::math::vec3 order_independent_composite(const order_independent_pixel& pixel,
                                                        const core::math::vec3& background) noexcept
    {
        if (pixel.optical_depth <= 0.0f)
        {
            return background;
        }
        const core::math::vec4& sum = pixel.accumulation;
        const bool overflowed = std::isinf(sum.x) || std::isinf(sum.y) || std::isinf(sum.z) || std::isinf(sum.w);
        const core::math::vec3 average = overflowed ? core::math::vec3{1.0f, 1.0f, 1.0f}
                                                    : core::math::vec3{sum.x, sum.y, sum.z} / std::max(sum.w, 1e-5f);
        const float transparency = order_independent_transparency(pixel);
        return average * (1.0f - transparency) + background * transparency;
    }
} // namespace rendering_engine
