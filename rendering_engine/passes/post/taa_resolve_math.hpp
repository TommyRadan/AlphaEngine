// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file taa_resolve_math.hpp
 * @brief The maths of the temporal-AA resolve, mirrored by
 *        shaders/passes/taa_resolve.hlsl.
 *
 * Device-free so it is unit-testable. Per pixel, the resolve:
 *
 * 1. picks, of its 3x3 neighbourhood, the texel closest to the camera
 *    (@ref closest_depth_texel) and reads the motion vector there, so an
 *    edge of a moving object carries the object's motion one texel out
 *    (closest-depth velocity dilation) and its silhouette does not trail
 *    the background's;
 * 2. fetches the history at @c uv - motion through a Catmull-Rom filter
 *    (@ref catmull_rom_weights), sharper than a bilinear fetch, which blurs
 *    a little more every frame it is reprojected;
 * 3. clips that history into the box the neighbourhood's colours span in
 *    YCoCg, mean ± @ref taa_variance_gamma standard deviations
 *    (@ref variance_box, @ref clip_to_box): history no longer matching the
 *    present frame, at a disocclusion or a lighting change, is pulled to the
 *    nearest colour it could plausibly have; YCoCg separates luma from
 *    chroma, so the box is tight where the eye notices;
 * 4. blends current and history with weights divided by one plus their
 *    luma (@ref resolve_blend), so a lone HDR highlight cannot dominate the
 *    accumulation and flicker.
 */

#pragma once

#include <array>
#include <cstddef>
#include <span>

#include <core/math/vec3.hpp>

namespace rendering_engine
{
    // How many standard deviations of the neighbourhood the variance box
    // spans around its mean.
    inline constexpr float taa_variance_gamma = 1.25f;

    // Converts linear RGB to YCoCg (Y the luma, Co and Cg the orange and
    // green chroma) and back; the pair is exact up to rounding.
    core::math::vec3 rgb_to_ycocg(const core::math::vec3& rgb);
    core::math::vec3 ycocg_to_rgb(const core::math::vec3& ycocg);

    // The weights of the four Catmull-Rom taps around a sample @p t
    // (0 <= t < 1) of the way from tap 1 to tap 2; they sum to one.
    std::array<float, 4> catmull_rom_weights(float t);

    // The index, into a row-major 3x3 neighbourhood of depths, of the one
    // closest to the camera (the smallest depth, the convention's near
    // plane at 0); the centre (4) wins a tie.
    std::size_t closest_depth_texel(const std::array<float, 9>& depths);

    // An axis-aligned box in colour space.
    struct colour_box
    {
        core::math::vec3 min{};
        core::math::vec3 max{};
    };

    // The box mean ± @p gamma standard deviations of @p samples (each
    // channel on its own), intersected with the box the samples span.
    colour_box variance_box(std::span<const core::math::vec3> samples, float gamma);

    // @p history moved toward the box's centre along the line between them
    // until it lies inside @p box; unchanged when it is inside already. The
    // chroma may lie outside by a half float's rounding of the box's luma.
    core::math::vec3 clip_to_box(const core::math::vec3& history, const colour_box& box);

    // The blend of @p current and @p history with @p feedback the history's
    // weight, each weight divided by one plus that colour's luma.
    core::math::vec3 resolve_blend(const core::math::vec3& current, const core::math::vec3& history, float feedback);
} // namespace rendering_engine
