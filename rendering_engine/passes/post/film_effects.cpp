// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/passes/post/film_effects.hpp>

#include <algorithm>
#include <cmath>

namespace
{
    bool chromatic_aberration_on(const rendering_engine::post_settings& post,
                                 const rendering_engine::lens_settings& lens) noexcept
    {
        return post.chromatic_aberration.enabled && lens.chromatic_aberration > 0.0f;
    }

    bool vignette_on(const rendering_engine::post_settings& post, const rendering_engine::lens_settings& lens) noexcept
    {
        return post.vignette.enabled && lens.vignette > 0.0f;
    }

    bool film_grain_on(const rendering_engine::post_settings& post,
                       const rendering_engine::lens_settings& lens) noexcept
    {
        return post.film_grain.enabled && lens.film_grain > 0.0f;
    }

    bool sharpen_on(const rendering_engine::post_settings& post, const rendering_engine::lens_settings& lens) noexcept
    {
        return post.sharpen.enabled && lens.sharpen > 0.0f;
    }
} // namespace

namespace rendering_engine
{
    bool film_effects_active(const post_settings& post, const lens_settings& lens) noexcept
    {
        return chromatic_aberration_on(post, lens) || vignette_on(post, lens) || film_grain_on(post, lens) ||
               sharpen_on(post, lens);
    }

    film_effects_block make_film_effects_block(const post_settings& post,
                                               const lens_settings& lens,
                                               uint32_t width,
                                               uint32_t height,
                                               uint64_t frame_index) noexcept
    {
        film_effects_block block{};
        if (width == 0 || height == 0)
        {
            return block;
        }
        const float aspect = static_cast<float>(width) / static_cast<float>(height);

        if (chromatic_aberration_on(post, lens))
        {
            // Red and blue part by 2 * aberration * |uv - centre| in uv,
            // which at a corner, 0.5 * sqrt(aspect^2 + 1) image heights from
            // the centre, is aberration * sqrt(aspect^2 + 1) heights.
            const float corner_gap = std::min(lens.chromatic_aberration, lens_settings::max_chromatic_aberration);
            block.aberration = corner_gap / std::sqrt((aspect * aspect) + 1.0f);
            block.aberration_samples = std::clamp(post.chromatic_aberration.samples,
                                                  chromatic_aberration_settings::min_samples,
                                                  chromatic_aberration_settings::max_samples);
        }

        if (vignette_on(post, lens))
        {
            // Measured in pixels (roundness 1) the offset from the centre is
            // (uv - centre) * (aspect, 1); across the image alike (0), it is
            // (uv - centre). Either way the corner lies at half the scale's
            // length, so 2 / |scale| puts it at 1.
            const float roundness = std::clamp(post.vignette.roundness, 0.0f, 1.0f);
            const float scale_x = 1.0f + ((aspect - 1.0f) * roundness);
            const float to_corner = 2.0f / std::sqrt((scale_x * scale_x) + 1.0f);
            const float smoothness = std::clamp(post.vignette.smoothness, vignette_settings::min_smoothness, 1.0f);
            block.vignette = std::min(lens.vignette, 1.0f);
            block.vignette_scale_x = scale_x * to_corner;
            block.vignette_scale_y = to_corner;
            block.vignette_start = 1.0f - smoothness;
            block.vignette_inverse_width = 1.0f / smoothness;
        }

        if (film_grain_on(post, lens))
        {
            // Noise in [-0.5, 0.5] times the amplitude, so the peak either
            // way is half of it.
            block.grain = 2.0f * film_grain_peak * std::min(lens.film_grain, 1.0f);
            block.grain_inverse_size = 1.0f / std::clamp(post.film_grain.size, 1.0f, film_grain_settings::max_size);
            block.grain_response = std::clamp(post.film_grain.response, 0.0f, 1.0f);
            block.grain_seed = static_cast<uint32_t>(frame_index);
        }

        if (sharpen_on(post, lens))
        {
            block.sharpen = std::min(lens.sharpen, 1.0f);
            block.sharpen_radius =
                std::clamp(post.sharpen.radius, sharpen_settings::min_radius, sharpen_settings::max_radius);
        }
        return block;
    }
} // namespace rendering_engine
