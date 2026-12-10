// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file variable_rate_shading.hpp
 * @brief How the scene pass's shading rate is chosen per tile of the
 *        screen: the classification the variable-rate shading pass runs on
 *        the GPU (@c shaders/passes/variable_rate_shading.hlsl), and its
 *        CPU twin, device-free and unit-tested.
 *
 * After AMD's FidelityFX variable shading: each tile of the previous
 * frame's image is shaded more coarsely along an axis where the
 * luminance hardly changes from one pixel to the next along it, and more
 * coarsely still where the image moves, since motion blurs what is drawn
 * there anyway. A tile's luminance is the HDR colour's, mapped into
 * [0, 1] perceptually (@ref vrs_perceptual_luma); along each axis the
 * largest step between neighbouring pixels of the tile is held against
 * the threshold, which grows with the fastest motion in the tile, in
 * pixels a frame:
 *
 * @code
 * threshold = contrast_threshold * (1 + motion_scale * motion)
 * a side halves where its largest step is under the threshold,
 * and quarters (with 4x4 rates) where it is under a quarter of it
 * @endcode
 *
 * The rate image the pass writes is one @c r8_uint texel per tile of the
 * device's shading rate tile size (gpu/shading_rate.hpp), which the scene
 * pass's opaque queue reads the next frame; its other queues, and the UI,
 * shade at full rate.
 */

#pragma once

#include <array>
#include <cstdint>
#include <span>

#include <core/export.hpp>
#include <rendering_engine/gpu/shading_rate.hpp>

namespace rendering_engine
{
    /** @brief The thresholds of the classification. */
    struct vrs_classification
    {
        /**
         * @brief The largest step of perceptual luminance between
         *        neighbouring pixels a side shades at half rate under, at
         *        rest.
         */
        float contrast_threshold{0.035f};

        /** @brief How much each pixel of motion a frame raises the threshold, as a share of it. */
        float motion_scale{0.25f};

        /** @brief Whether the 4x rates may be chosen (@c device_features::shading_rate_4x4). */
        bool allow_4x4{false};
    };

    /**
     * @brief The luminance the classification measures steps in: the HDR
     *        colour's luminance, compressed into [0, 1] by @c L / (1 + L)
     *        and brought nearer to how bright it looks by a square root.
     */
    ALPHA_API float vrs_perceptual_luma(float red, float green, float blue) noexcept;

    /**
     * @brief The rate of one tile, from the perceptual luminance @p luma of
     *        its @p width x @p height pixels, row by row, and the fastest
     *        motion in it, @p motion_pixels a frame.
     */
    ALPHA_API gpu::shading_rate classify_shading_rate_tile(std::span<const float> luma,
                                                           uint32_t width,
                                                           uint32_t height,
                                                           float motion_pixels,
                                                           const vrs_classification& settings);

    /** @brief The floats of the classification pass's parameter block, @ref pack_vrs_params. */
    constexpr uint32_t vrs_param_floats = 12;

    /**
     * @brief The classification pass's parameter block: the tile size, the
     *        scene's size in pixels and in tiles, the thresholds, whether
     *        the 4x rates are allowed and whether motion vectors are bound,
     *        laid out as @c shaders/passes/variable_rate_shading.hlsl reads
     *        it.
     */
    ALPHA_API std::array<float, vrs_param_floats> pack_vrs_params(
        uint32_t tile, uint32_t width, uint32_t height, const vrs_classification& settings, bool has_motion);

    /** @brief The 32-bit words of the buffer the pass writes @p texels rate texels into, four to a word. */
    constexpr uint32_t vrs_rate_words(uint32_t texels) noexcept
    {
        return (texels + 3u) / 4u;
    }

    /** @brief The colour the tools' overlay shows the rate @p rate in: red where it is coarsest, clear at 1x1. */
    ALPHA_API std::array<float, 4> vrs_overlay_color(gpu::shading_rate rate) noexcept;
} // namespace rendering_engine
