// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file texture_sampler.hpp
 * @brief How a texture is sampled: its wrap modes and filters, as an
 *        importer reads them from a file, with no dependency on the GPU.
 */

#pragma once

#include <cstdint>

namespace assets
{
    /** @brief How texture coordinates outside [0, 1] are read along one axis. */
    enum class texture_wrap : uint8_t
    {
        repeat,          /**< The texture tiles. */
        clamp_to_edge,   /**< The edge texel stretches on. */
        mirrored_repeat, /**< The texture tiles, every other tile mirrored. */
    };

    /** @brief How texels are filtered within one mip level. */
    enum class texture_filter : uint8_t
    {
        nearest, /**< The nearest texel. */
        linear,  /**< The four nearest texels, blended. */
    };

    /** @brief How a minified texture reads its mip chain. */
    enum class texture_mip_filter : uint8_t
    {
        none,    /**< The base level alone. */
        nearest, /**< The nearest level. */
        linear,  /**< The two nearest levels, blended. */
    };

    /**
     * @brief A texture's sampling: the wrap mode of each axis and the
     *        magnification, minification and mip filters.
     *
     * The default is the engine's own sampling of a surface texture: it
     * repeats on both axes and filters linearly within and between its
     * levels (trilinear), which the renderer filters anisotropically as
     * well. A material map read with the default sampling is read through
     * its texture's own sampler; any other names a sampler of its own.
     */
    struct texture_sampler
    {
        texture_wrap wrap_u{texture_wrap::repeat};
        texture_wrap wrap_v{texture_wrap::repeat};
        texture_filter mag_filter{texture_filter::linear};
        texture_filter min_filter{texture_filter::linear};
        texture_mip_filter mip_filter{texture_mip_filter::linear};

        /** @brief Field-wise equality. */
        bool operator==(const texture_sampler&) const = default;
    };
} // namespace assets
