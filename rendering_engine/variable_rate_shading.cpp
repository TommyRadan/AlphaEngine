// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/variable_rate_shading.hpp>

#include <algorithm>
#include <cmath>
#include <vector>

namespace rendering_engine
{
    float vrs_perceptual_luma(float red, float green, float blue) noexcept
    {
        const float luminance = std::max(0.2126f * red + 0.7152f * green + 0.0722f * blue, 0.0f);
        return std::sqrt(luminance / (1.0f + luminance));
    }

    gpu::shading_rate classify_shading_rate_tile(std::span<const float> luma,
                                                 uint32_t width,
                                                 uint32_t height,
                                                 float motion_pixels,
                                                 const vrs_classification& settings)
    {
        if (width == 0u || height == 0u || luma.size() < static_cast<size_t>(width) * height)
        {
            return gpu::shading_rate::r1x1;
        }
        float step_x = 0.0f;
        float step_y = 0.0f;
        for (uint32_t y = 0; y < height; ++y)
        {
            for (uint32_t x = 0; x < width; ++x)
            {
                const float here = luma[static_cast<size_t>(y) * width + x];
                if (x + 1u < width)
                {
                    step_x = std::max(step_x, std::abs(luma[static_cast<size_t>(y) * width + x + 1u] - here));
                }
                if (y + 1u < height)
                {
                    step_y = std::max(step_y, std::abs(luma[static_cast<size_t>(y + 1u) * width + x] - here));
                }
            }
        }
        const float threshold =
            settings.contrast_threshold * (1.0f + settings.motion_scale * std::max(motion_pixels, 0.0f));
        const auto side = [&](float step) -> uint32_t
        {
            if (settings.allow_4x4 && step < 0.25f * threshold)
            {
                return 4u;
            }
            return step < threshold ? 2u : 1u;
        };
        return gpu::make_shading_rate(side(step_x), side(step_y));
    }

    std::array<float, vrs_param_floats>
    pack_vrs_params(uint32_t tile, uint32_t width, uint32_t height, const vrs_classification& settings, bool has_motion)
    {
        std::array<float, vrs_param_floats> params{};
        params[0] = static_cast<float>(tile);
        params[1] = static_cast<float>(width);
        params[2] = static_cast<float>(height);
        params[3] = static_cast<float>(gpu::shading_rate_image_extent(width, tile));
        params[4] = static_cast<float>(gpu::shading_rate_image_extent(height, tile));
        params[5] = settings.contrast_threshold;
        params[6] = settings.motion_scale;
        params[7] = settings.allow_4x4 ? 1.0f : 0.0f;
        params[8] = has_motion ? 1.0f : 0.0f;
        return params;
    }

    gpu::rasterization_rate_map vrs_rasterization_rate_map(
        std::span<const uint32_t> rate_words, uint32_t tiles_x, uint32_t tiles_y, uint32_t width, uint32_t height)
    {
        gpu::rasterization_rate_map map;
        if (tiles_x == 0 || tiles_y == 0 || width == 0 || height == 0)
        {
            return map;
        }
        map.screen_width = width;
        map.screen_height = height;
        // The narrowest side asked for along each column and row of tiles.
        std::vector<uint32_t> column_side(tiles_x, 4u);
        std::vector<uint32_t> row_side(tiles_y, 4u);
        for (uint32_t y = 0; y < tiles_y; ++y)
        {
            for (uint32_t x = 0; x < tiles_x; ++x)
            {
                const gpu::shading_rate rate = vrs_unpack_rate(rate_words, y * tiles_x + x);
                column_side[x] = std::min(column_side[x], gpu::shading_rate_width(rate));
                row_side[y] = std::min(row_side[y], gpu::shading_rate_height(rate));
            }
        }
        map.columns.reserve(tiles_x);
        for (const uint32_t side : column_side)
        {
            map.columns.push_back(gpu::rasterization_rate_quality(side));
        }
        map.rows.reserve(tiles_y);
        for (const uint32_t side : row_side)
        {
            map.rows.push_back(gpu::rasterization_rate_quality(side));
        }
        return map;
    }

    std::vector<float> pack_rate_map_mapping(const gpu::rasterization_rate_layout& layout)
    {
        if (layout.physical_x.empty() || layout.physical_y.empty())
        {
            return {};
        }
        std::vector<float> mapping;
        mapping.reserve(1 + layout.physical_x.size() + layout.physical_y.size());
        mapping.push_back(static_cast<float>(layout.physical_x.size()));
        mapping.insert(mapping.end(), layout.physical_x.begin(), layout.physical_x.end());
        mapping.insert(mapping.end(), layout.physical_y.begin(), layout.physical_y.end());
        return mapping;
    }

    std::array<float, 4> vrs_overlay_color(gpu::shading_rate rate) noexcept
    {
        // The shaded share of the block: 1 at full rate, 1/16 at 4x4.
        const float pixels = static_cast<float>(gpu::shading_rate_width(rate) * gpu::shading_rate_height(rate));
        if (pixels <= 1.0f)
        {
            return {0.0f, 0.0f, 0.0f, 0.0f};
        }
        // 2 pixels a fragment yellow, 4 orange, 8 and 16 red.
        const float coarseness = std::min((pixels - 1.0f) / 7.0f, 1.0f);
        return {1.0f, 1.0f - 0.85f * coarseness, 0.0f, 0.25f + 0.2f * coarseness};
    }
} // namespace rendering_engine
