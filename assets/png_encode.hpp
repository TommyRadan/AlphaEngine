// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace assets
{
    /**
     * @brief Encodes tightly packed RGBA8 pixels, top row first, as a PNG file
     *        image (8 bits per channel, colour type 6, no interlacing).
     *
     * The pixel data is stored in uncompressed deflate blocks, so the file is
     * about four bytes per pixel larger than the image itself: the encoder
     * needs no compression library, and its output is identical for identical
     * pixels, which is what screenshots for comparisons need. Every PNG reader
     * accepts it.
     *
     * @param rgba   @p width × @p height × 4 bytes.
     * @return the file's bytes, or an empty vector when @p width or @p height
     *         is 0 or @p rgba is null.
     */
    std::vector<std::uint8_t> encode_png_rgba8(const std::uint8_t* rgba, std::uint32_t width, std::uint32_t height);

    /**
     * @brief Encodes tightly packed 16-bit samples, top row first, as a
     *        greyscale PNG file image (16 bits per sample, colour type 0, no
     *        interlacing), stored as @ref encode_png_rgba8 stores its pixels:
     *        the form a terrain's heightmap is written back in
     *        (assets/terrain.hpp).
     *
     * @param samples  @p width × @p height samples.
     * @return the file's bytes, or an empty vector when @p width or
     *         @p height is 0 or @p samples is null.
     */
    std::vector<std::uint8_t>
    encode_png_gray16(const std::uint16_t* samples, std::uint32_t width, std::uint32_t height);
} // namespace assets
