// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file film_effects.hpp
 * @brief The device-free half of the film effects @c tonemap_pass draws (chromatic aberration, vignette, film grain
 *        and sharpening): whether a camera's lens asks for any of them, and the parameters its film variant reads,
 *        mirrored by the @c Tonemap block of @c shaders/passes/tonemap.hlsl.
 *
 * Every effect is measured on the image's own coordinates, uv in [0, 1] from its top-left corner, whatever its size:
 *
 *  - Chromatic aberration samples the HDR image at
 *    centre + (uv - centre) * (1 + @ref film_effects_block::aberration * (2 t - 1)) for t from 0 (red) to 1 (blue),
 *    so red and blue part by 2 * aberration * |uv - centre|, which at the corners is the lens's
 *    @c lens_settings::chromatic_aberration of the image's height.
 *  - The vignette's distance from the centre, length((uv - centre) * scale), is 1 at the corners for any
 *    roundness; the darkening eases in from @ref film_effects_block::vignette_start to 1.
 *  - The grain is value noise over cells of the grain's size in output pixels, seeded by the frame.
 *  - The sharpening compares a pixel with its four neighbours @ref film_effects_block::sharpen_radius pixels of the
 *    HDR image away.
 */

#pragma once

#include <array>
#include <cstdint>

#include <core/export.hpp>
#include <rendering_engine/camera/lens_settings.hpp>
#include <rendering_engine/post_settings.hpp>

namespace rendering_engine
{
    /**
     * @brief The film effects' parameters: the part of the tonemap pass's @c Tonemap block, after the 16 bytes every
     *        variant reads, that its @c USE_FILM_EFFECTS variant reads.
     *
     * An effect that is off has its strength (@ref aberration, @ref vignette, @ref grain, @ref sharpen) at 0, which
     * the shader skips; its other fields are then 0 as well. Each field is four bytes, in the order of the shader's
     * block.
     */
    struct film_effects_block
    {
        /// How much a sample's distance from the centre is scaled per unit
        /// of (2 t - 1), t from 0 (red) to 1 (blue).
        float aberration{0.0f};
        /// Samples along the line through each pixel.
        int32_t aberration_samples{0};

        /// How much the corners darken.
        float vignette{0.0f};
        /// The scale of (uv - centre) whose length is 1 at the corners.
        float vignette_scale_x{0.0f};
        float vignette_scale_y{0.0f};
        /// The distance at which the darkening starts, and 1 over the
        /// distance from there to the corners.
        float vignette_start{0.0f};
        float vignette_inverse_width{0.0f};

        /// The grain's amplitude: noise in [-0.5, 0.5] times this is added
        /// to a mid-tone's displayed colour.
        float grain{0.0f};
        /// 1 over the size of a grain, in output pixels.
        float grain_inverse_size{0.0f};
        /// From 0, grain over every brightness alike, to 1, grain only in
        /// the mid-tones.
        float grain_response{0.0f};
        /// The seed of this frame's grain.
        uint32_t grain_seed{0};

        /// How much a pixel's difference from its neighbours' mean grows.
        float sharpen{0.0f};
        /// Distance of the neighbours, in pixels of the HDR image.
        float sharpen_radius{0.0f};

        /// Pads the block to a whole number of 16-byte rows.
        std::array<float, 3> padding{};
    };

    static_assert(sizeof(film_effects_block) == 64, "film_effects_block mirrors the shader's block");

    /// The most the grain moves a mid-tone's displayed colour, either way, at
    /// @c lens_settings::film_grain 1: an eighth of its range.
    inline constexpr float film_grain_peak = 0.125f;

    /**
     * @brief Whether @p lens asks for any film effect @p post lets it have: one whose strength is above 0 while its
     *        post setting is on.
     */
    ALPHA_API bool film_effects_active(const post_settings& post, const lens_settings& lens) noexcept;

    /**
     * @brief The film effects' block for an image @p width by @p height pixels on frame @p frame_index, from the
     *        camera's @p lens and the renderer's @p post settings, each setting held to its range.
     *
     * An effect the lens does not ask for, or the post settings turn off, is left at 0, and so is every effect of an
     * image without area.
     */
    ALPHA_API film_effects_block make_film_effects_block(const post_settings& post,
                                                         const lens_settings& lens,
                                                         uint32_t width,
                                                         uint32_t height,
                                                         uint64_t frame_index) noexcept;
} // namespace rendering_engine
