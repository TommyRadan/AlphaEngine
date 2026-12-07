// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file lens_flare.hpp
 * @brief The device-free half of the lens flare @c bloom_pass draws: whether a camera's lens asks for one, and the
 *        parameters its flare stage reads, mirrored by the @c LensFlare block of @c shaders/passes/lens_flare.hlsl.
 *
 * A lens reflects a bright light back and forth between its elements onto the sensor, at points along the line from
 * the light through the image's centre. The flare stage gathers, for each pixel, the highlights at the points that
 * reflect onto it: mirrored through the centre, the pixel at uv gathers the ghosts from
 *
 *     m + (centre - m) * @ref lens_flare_block::ghost_spacing * i,  m = 1 - uv,  i = 0 .. ghost_count - 1,
 *
 * and the halo, @ref lens_flare_block::halo_strength as bright, from m moved @ref lens_flare_block::halo_radius image
 * heights toward the centre, which draws a ring of that radius around the centre for a light at it. Each sample is
 * split into its colours by
 * @ref lens_flare_block::dispersion image heights along the line, and weighs less the farther it lies from the centre.
 */

#pragma once

#include <cstdint>

#include <core/export.hpp>
#include <rendering_engine/camera/lens_settings.hpp>
#include <rendering_engine/post_settings.hpp>

namespace rendering_engine
{
    /**
     * @brief The lens flare's parameters, the flare stage's @c LensFlare block: the renderer's
     *        @ref lens_flare_settings held to their ranges, and the image's aspect. Each field is four bytes, in the
     *        order of the shader's block.
     */
    struct lens_flare_block
    {
        /// Brightness a blurred highlight needs, past bloom's threshold, to
        /// flare.
        float threshold{0.0f};
        /// Ghosts each pixel gathers.
        int32_t ghost_count{0};
        /// The step between ghosts, a fraction of the way to the centre.
        float ghost_spacing{0.0f};
        /// The halo's radius, in image heights.
        float halo_radius{0.0f};
        /// The halo's brightness beside the ghosts'.
        float halo_strength{0.0f};
        /// How far the red and the blue of a sample part, in image heights.
        float dispersion{0.0f};
        /// The image's width over its height.
        float aspect{1.0f};
        /// Pads the block to a whole number of 16-byte rows.
        float padding{0.0f};

        constexpr bool operator==(const lens_flare_block& other) const noexcept = default;
    };

    static_assert(sizeof(lens_flare_block) == 32, "lens_flare_block mirrors the shader's block");

    /**
     * @brief Whether @p lens asks for a lens flare (@c lens_settings::lens_flare above 0) while @p post lets it have
     *        one.
     */
    ALPHA_API bool lens_flare_active(const post_settings& post, const lens_settings& lens) noexcept;

    /**
     * @brief The flare stage's block for an image @p width by @p height pixels, from the renderer's @p settings,
     *        each held to its range; an image without area has an aspect of 1.
     */
    ALPHA_API lens_flare_block make_lens_flare_block(const lens_flare_settings& settings,
                                                     uint32_t width,
                                                     uint32_t height) noexcept;

    /**
     * @brief The factor the flare is added over the HDR image by: the lens's @c lens_settings::lens_flare held to
     *        [0, @c lens_settings::max_lens_flare].
     */
    ALPHA_API float lens_flare_strength(const lens_settings& lens) noexcept;
} // namespace rendering_engine
