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
 *
 * A device with no shading rate image but rasterization rate maps
 * (gpu/rasterization_rate.hpp: Metal) cannot vary the rate tile by tile,
 * only column by column and row by row; @ref vrs_rasterization_rate_map
 * collapses the classification to that, each column of tiles taking the
 * finest horizontal rate any of its tiles asks for and each row the
 * finest vertical one, so no tile shades coarser than it asked.
 */

#pragma once

#include <array>
#include <cstdint>
#include <span>
#include <vector>

#include <core/export.hpp>
#include <rendering_engine/gpu/rasterization_rate.hpp>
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

    /**
     * @brief The rate of texel @p index of the rate buffer the pass writes,
     *        four texels to a word, the first in the low byte; 1x1 past
     *        the end of @p words.
     */
    constexpr gpu::shading_rate vrs_unpack_rate(std::span<const uint32_t> words, uint32_t index) noexcept
    {
        const uint32_t word = index / 4u;
        if (word >= words.size())
        {
            return gpu::shading_rate::r1x1;
        }
        return static_cast<gpu::shading_rate>((words[word] >> ((index % 4u) * 8u)) & 0xffu);
    }

    /**
     * @brief The rasterization rate map of a @p width x @p height screen
     *        from the classification of its @p tiles_x x @p tiles_y tiles
     *        in @p rate_words (as the pass writes them, @ref vrs_unpack_rate):
     *        a column zone per column of tiles at the finest horizontal
     *        rate of its tiles, and a row zone per row of tiles at the
     *        finest vertical rate. A zone is an equal share of the screen,
     *        so where the tiles do not divide it the zones lie within a
     *        tile of them. An empty map (no zones) for an empty screen.
     */
    ALPHA_API gpu::rasterization_rate_map vrs_rasterization_rate_map(
        std::span<const uint32_t> rate_words, uint32_t tiles_x, uint32_t tiles_y, uint32_t width, uint32_t height);

    /**
     * @brief The side, in pixels, of the tiles the classification runs on
     *        for a rasterization rate map, which has no tile size of its
     *        own.
     */
    constexpr uint32_t vrs_rate_map_tile = 16;

    /**
     * @brief The buffer the resolve of a scene drawn through a rate map
     *        reads (@c shaders/passes/rasterization_rate_resolve.hlsl): the
     *        screen's width, then @p layout's physical x of each screen
     *        column, then its physical y of each row. Empty for a layout
     *        with no columns or rows.
     */
    ALPHA_API std::vector<float> pack_rate_map_mapping(const gpu::rasterization_rate_layout& layout);

    /** @brief The colour the tools' overlay shows the rate @p rate in: red where it is coarsest, clear at 1x1. */
    ALPHA_API std::array<float, 4> vrs_overlay_color(gpu::shading_rate rate) noexcept;
} // namespace rendering_engine
