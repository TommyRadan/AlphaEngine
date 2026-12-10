// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file shading_rate.hpp
 * @brief Variable-rate shading in the RHI: the rates a draw, or a tile of
 *        the screen, is shaded at, and the arithmetic of the image that
 *        names a rate per tile.
 *
 * A rate of @c w x @c h shades one fragment for each block of @c w by
 * @c h pixels, its result written to every covered sample of the block.
 * A device reports what it can do in @c device_features:
 * @c variable_rate_shading, a rate per draw
 * (@c render_pass_encoder::set_shading_rate), and @c shading_rate_image,
 * a rate per tile of @c shading_rate_tile_size pixels read from an
 * @c r8_uint texture (@c render_pass_descriptor::shading_rate_image) whose
 * texels hold @ref shading_rate values. The rates above 2x2 are there
 * where @c shading_rate_4x4 says so; a device shades a rate it lacks at
 * the nearest smaller one it has.
 *
 * A texel's value is the rate's encoding, @c (log2(w) << 2) | log2(h),
 * the one Vulkan's fragment shading rate attachment and Direct3D 12's
 * shading rate image both read, so one image serves either. Vulkan's
 * is @c VK_KHR_fragment_shading_rate: the draw's rate is the pipeline's,
 * dynamic state, and the image an attachment of the dynamic-rendering
 * instance. Direct3D 12's are its variable-rate shading tiers: tier 1 a
 * rate per draw (@c RSSetShadingRate), tier 2 the image
 * (@c RSSetShadingRateImage). Metal, WebGPU and the null device report
 * neither, and draw everything at full rate.
 *
 * Device-free and unit-tested.
 */

#pragma once

#include <cstdint>

namespace rendering_engine::gpu
{
    /** @brief A shading rate: one fragment per block of pixels, by its width and height, as both APIs encode it. */
    enum class shading_rate : uint8_t
    {
        r1x1 = 0x0,
        r1x2 = 0x1,
        r2x1 = 0x4,
        r2x2 = 0x5,
        r2x4 = 0x6,
        r4x2 = 0x9,
        r4x4 = 0xa,
    };

    /** @brief The rate of @p width by @p height pixels, each 1, 2 or 4, clamped to a rate both APIs name. */
    constexpr shading_rate make_shading_rate(uint32_t width, uint32_t height) noexcept
    {
        const auto log2 = [](uint32_t size) -> uint32_t { return size >= 4u ? 2u : size >= 2u ? 1u : 0u; };
        uint32_t w = log2(width);
        uint32_t h = log2(height);
        // 1x4 and 4x1 are no rate: the long side gives up a step.
        if (w == 0u && h == 2u)
        {
            h = 1u;
        }
        if (h == 0u && w == 2u)
        {
            w = 1u;
        }
        return static_cast<shading_rate>((w << 2u) | h);
    }

    /** @brief The width of the block @p rate shades once, in pixels. */
    constexpr uint32_t shading_rate_width(shading_rate rate) noexcept
    {
        return 1u << ((static_cast<uint32_t>(rate) >> 2u) & 3u);
    }

    /** @brief The height of the block @p rate shades once, in pixels. */
    constexpr uint32_t shading_rate_height(shading_rate rate) noexcept
    {
        return 1u << (static_cast<uint32_t>(rate) & 3u);
    }

    /** @brief The value an image texel holds for @p rate. */
    constexpr uint8_t shading_rate_texel(shading_rate rate) noexcept
    {
        return static_cast<uint8_t>(rate);
    }

    /**
     * @brief @p rate on a device without the rates above 2x2
     *        (@p allow_4x4 false): each side shortened to 2 at most.
     */
    constexpr shading_rate supported_shading_rate(shading_rate rate, bool allow_4x4) noexcept
    {
        if (allow_4x4)
        {
            return rate;
        }
        const uint32_t w = shading_rate_width(rate) > 2u ? 2u : shading_rate_width(rate);
        const uint32_t h = shading_rate_height(rate) > 2u ? 2u : shading_rate_height(rate);
        return make_shading_rate(w, h);
    }

    /** @brief The width or height, in texels, of the shading rate image that covers @p pixels in tiles of @p tile. */
    constexpr uint32_t shading_rate_image_extent(uint32_t pixels, uint32_t tile) noexcept
    {
        return tile == 0u ? 0u : (pixels + tile - 1u) / tile;
    }

    /**
     * @brief The square tile, in pixels, a device whose shading rate image
     *        texels may be from @p min_width x @p min_height to
     *        @p max_width x @p max_height (powers of two) covers: the
     *        smallest square within both bounds, or 0 when none is.
     *
     * Vulkan reports a range of texel sizes
     * (@c minFragmentShadingRateAttachmentTexelSize to
     * @c maxFragmentShadingRateAttachmentTexelSize); Direct3D 12 one
     * square size, its @c ShadingRateImageTileSize.
     */
    constexpr uint32_t
    shading_rate_square_tile(uint32_t min_width, uint32_t min_height, uint32_t max_width, uint32_t max_height) noexcept
    {
        uint32_t tile = 1u;
        const uint32_t smallest = min_width > min_height ? min_width : min_height;
        while (tile < smallest && tile < (1u << 16u))
        {
            tile <<= 1u;
        }
        return tile <= max_width && tile <= max_height && smallest > 0u ? tile : 0u;
    }
} // namespace rendering_engine::gpu
