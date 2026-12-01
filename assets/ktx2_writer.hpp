// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file ktx2_writer.hpp
 * @brief Writes an RGBA8 image as a KTX2 container, with its mip chain:
 *        the texture form the cook step ships.
 */

#pragma once

#include <cstddef>
#include <vector>

#include <assets/color.hpp>
#include <assets/image.hpp>

namespace assets
{
    /**
     * @brief The mip chain of @p base: @p base itself, then every level
     *        halved (rounding down, at least 1) down to 1x1, each texel the
     *        average of the up to four texels it covers.
     *
     * The average is taken on the stored values, whatever colour space they
     * are in, which is what the device's own mip generation does for an
     * upload. An empty image has an empty chain.
     */
    std::vector<image> build_mip_chain(const image& base);

    /**
     * @brief @p base as a KTX2 file: one 2D texture of
     *        @c VK_FORMAT_R8G8B8A8_SRGB (for @c color_space::srgb) or
     *        @c _UNORM (@c linear), with its full mip chain when @p mipmaps is
     *        set (see @ref build_mip_chain) or level 0 alone, no
     *        supercompression and a basic data format descriptor naming the
     *        channels and the transfer function.
     *
     * The levels are stored smallest first, as the format recommends, each
     * at a 4-byte aligned offset. The engine's KTX2 decoder reads it back
     * as the pre-built RGBA8 levels; an empty image writes nothing.
     */
    std::vector<std::byte> encode_ktx2_rgba8(const image& base, color_space space, bool mipmaps);
} // namespace assets
