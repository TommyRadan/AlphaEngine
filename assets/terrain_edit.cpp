// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <assets/terrain_edit.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <utility>
#include <vector>

namespace
{
    constexpr float max_sample = 65535.0f;

    // The columns or rows of a map of @p count texels or samples, the first
    // at @p first metres and each @p step on (negative when the rows run
    // along -Y), whose positions lie within @p reach of @p centre.
    std::pair<uint32_t, uint32_t> span_within(float first, float step, uint32_t count, float centre, float reach)
    {
        const float a = (centre - reach - first) / step;
        const float b = (centre + reach - first) / step;
        const float low = std::ceil(std::min(a, b));
        const float high = std::floor(std::max(a, b));
        const float last = static_cast<float>(count) - 1.0f;
        if (high < 0.0f || low > last || count == 0)
        {
            return {0u, 0u};
        }
        return {static_cast<uint32_t>(std::max(low, 0.0f)), static_cast<uint32_t>(std::min(high, last)) + 1u};
    }

    // The splat map texel at the centre of the cell (@p column, @p row) of a
    // heightmap of @p cells cells across.
    bool is_cell_hole(const assets::image& splat, uint32_t cells, uint32_t column, uint32_t row) noexcept
    {
        const uint32_t width = splat.get_width();
        const uint32_t height = splat.get_height();
        const auto x = static_cast<uint32_t>((static_cast<float>(column) + 0.5f) / static_cast<float>(cells) *
                                             static_cast<float>(width));
        const auto y = static_cast<uint32_t>((static_cast<float>(row) + 0.5f) / static_cast<float>(cells) *
                                             static_cast<float>(height));
        return assets::is_terrain_hole(splat.get_pixel(std::min(x, width - 1u), std::min(y, height - 1u)));
    }

    assets::terrain_rect sculpt(assets::heightmap& heights,
                                float size,
                                float height_scale,
                                const core::math::vec2& centre,
                                float centre_height,
                                const assets::terrain_brush& brush)
    {
        if (!heights.valid() || !(size > 0.0f) || height_scale == 0.0f)
        {
            return {};
        }
        const uint32_t resolution = heights.resolution;
        const float spacing = size / static_cast<float>(resolution - 1u);
        const float half = size * 0.5f;
        // Columns run along +X from the -X edge, rows along -Y from the +Y edge.
        const auto [first_column, end_column] = span_within(-half, spacing, resolution, centre.x, brush.radius);
        const auto [first_row, end_row] = span_within(half, -spacing, resolution, centre.y, brush.radius);
        if (first_column >= end_column || first_row >= end_row)
        {
            return {};
        }

        // Smoothing reads the heights as they were before this application,
        // a sample around the edited ones included.
        const uint32_t read_x = first_column > 0 ? first_column - 1u : 0u;
        const uint32_t read_y = first_row > 0 ? first_row - 1u : 0u;
        const uint32_t read_end_x = std::min(end_column + 1u, resolution);
        const uint32_t read_end_y = std::min(end_row + 1u, resolution);
        const uint32_t read_width = read_end_x - read_x;
        std::vector<uint16_t> before;
        if (brush.mode == assets::terrain_brush_mode::smooth)
        {
            before.reserve(static_cast<std::size_t>(read_width) * (read_end_y - read_y));
            for (uint32_t row = read_y; row < read_end_y; ++row)
            {
                const uint16_t* source = heights.samples.data() + static_cast<std::size_t>(row) * resolution;
                before.insert(before.end(), source + read_x, source + read_end_x);
            }
        }
        const auto read = [&](uint32_t column, uint32_t row)
        {
            column = std::clamp(column, read_x, read_end_x - 1u);
            row = std::clamp(row, read_y, read_end_y - 1u);
            return static_cast<float>(before[static_cast<std::size_t>(row - read_y) * read_width + column - read_x]);
        };

        const float to_samples = max_sample / height_scale;
        const float blend = std::clamp(brush.strength, 0.0f, 1.0f);
        const float target = centre_height * to_samples;
        assets::terrain_rect changed{};
        for (uint32_t row = first_row; row < end_row; ++row)
        {
            const float y = half - static_cast<float>(row) * spacing;
            for (uint32_t column = first_column; column < end_column; ++column)
            {
                const float x = -half + static_cast<float>(column) * spacing;
                const float weight = assets::terrain_brush_weight(brush, std::hypot(x - centre.x, y - centre.y));
                if (weight <= 0.0f)
                {
                    continue;
                }
                uint16_t& sample = heights.samples[static_cast<std::size_t>(row) * resolution + column];
                const auto current = static_cast<float>(sample);
                float next = current;
                switch (brush.mode)
                {
                case assets::terrain_brush_mode::raise:
                    next = current + brush.strength * weight * to_samples;
                    break;
                case assets::terrain_brush_mode::lower:
                    next = current - brush.strength * weight * to_samples;
                    break;
                case assets::terrain_brush_mode::smooth:
                {
                    float sum = 0.0f;
                    for (int dy = -1; dy <= 1; ++dy)
                    {
                        for (int dx = -1; dx <= 1; ++dx)
                        {
                            sum += read(static_cast<uint32_t>(static_cast<int>(column) + dx),
                                        static_cast<uint32_t>(static_cast<int>(row) + dy));
                        }
                    }
                    next = current + (sum / 9.0f - current) * blend * weight;
                    break;
                }
                case assets::terrain_brush_mode::flatten:
                    next = current + (target - current) * blend * weight;
                    break;
                case assets::terrain_brush_mode::paint:
                case assets::terrain_brush_mode::hole:
                    break;
                }
                const auto rounded = static_cast<uint16_t>(std::clamp(std::round(next), 0.0f, max_sample));
                if (rounded != sample)
                {
                    sample = rounded;
                    changed.merge({column, row, column + 1u, row + 1u});
                }
            }
        }
        return changed;
    }

    assets::terrain_rect
    paint(assets::image& splat, float size, const core::math::vec2& centre, const assets::terrain_brush& brush)
    {
        const uint32_t width = splat.get_width();
        const uint32_t height = splat.get_height();
        if (width == 0 || height == 0 || !(size > 0.0f) || brush.layer > 3u)
        {
            return {};
        }
        const float half = size * 0.5f;
        const float texel_x = size / static_cast<float>(width);
        const float texel_y = size / static_cast<float>(height);
        // Texel centres: columns along +X from the -X edge, rows along -Y from the +Y edge.
        const auto [first_column, end_column] =
            span_within(-half + texel_x * 0.5f, texel_x, width, centre.x, brush.radius);
        const auto [first_row, end_row] = span_within(half - texel_y * 0.5f, -texel_y, height, centre.y, brush.radius);
        const float blend = std::clamp(brush.strength, 0.0f, 1.0f);
        assets::terrain_rect changed{};
        for (uint32_t row = first_row; row < end_row; ++row)
        {
            const float y = half - (static_cast<float>(row) + 0.5f) * texel_y;
            for (uint32_t column = first_column; column < end_column; ++column)
            {
                const float x = -half + (static_cast<float>(column) + 0.5f) * texel_x;
                const float weight = assets::terrain_brush_weight(brush, std::hypot(x - centre.x, y - centre.y));
                if (weight <= 0.0f)
                {
                    continue;
                }
                const assets::color current = splat.get_pixel(column, row);
                assets::color next = current;
                if (brush.mode == assets::terrain_brush_mode::hole)
                {
                    if (weight >= 0.5f)
                    {
                        next = assets::color{0, 0, 0, 0};
                    }
                }
                else
                {
                    // The painted layer's weight grows towards 255 and the
                    // others shrink in proportion.
                    const float amount = blend * weight;
                    std::array<uint8_t*, 4> channels{&next.r, &next.g, &next.b, &next.a};
                    for (uint32_t layer = 0; layer < 4u; ++layer)
                    {
                        const auto value = static_cast<float>(*channels[layer]);
                        const float painted =
                            layer == brush.layer ? value + (255.0f - value) * amount : value * (1.0f - amount);
                        *channels[layer] = static_cast<uint8_t>(std::clamp(std::round(painted), 0.0f, 255.0f));
                    }
                }
                if (next.r != current.r || next.g != current.g || next.b != current.b || next.a != current.a)
                {
                    splat.set_pixel(column, row, next);
                    changed.merge({column, row, column + 1u, row + 1u});
                }
            }
        }
        return changed;
    }
} // namespace

float assets::terrain_brush_weight(const terrain_brush& brush, float distance) noexcept
{
    if (!(brush.radius > 0.0f) || distance >= brush.radius)
    {
        return 0.0f;
    }
    const float falloff = std::clamp(brush.falloff, 0.0f, 1.0f);
    const float inner = 1.0f - falloff;
    const float d = distance / brush.radius;
    if (d <= inner || falloff <= 0.0f)
    {
        return 1.0f;
    }
    const float t = (d - inner) / falloff;
    return 1.0f - t * t * (3.0f - 2.0f * t);
}

assets::terrain_edit assets::apply_terrain_brush(heightmap& heights,
                                                 image& splat,
                                                 float size,
                                                 float height_scale,
                                                 const core::math::vec2& centre,
                                                 float centre_height,
                                                 const terrain_brush& brush)
{
    terrain_edit edit{};
    if (!(brush.radius > 0.0f))
    {
        return edit;
    }
    switch (brush.mode)
    {
    case terrain_brush_mode::raise:
    case terrain_brush_mode::lower:
    case terrain_brush_mode::smooth:
    case terrain_brush_mode::flatten:
        edit.samples = sculpt(heights, size, height_scale, centre, centre_height, brush);
        break;
    case terrain_brush_mode::paint:
    case terrain_brush_mode::hole:
        edit.texels = paint(splat, size, centre, brush);
        break;
    }
    return edit;
}

bool assets::is_terrain_sample_hole(const image& splat, uint32_t resolution, uint32_t column, uint32_t row) noexcept
{
    if (splat.get_width() == 0 || splat.get_height() == 0 || resolution < 2 || column >= resolution ||
        row >= resolution)
    {
        return false;
    }
    const uint32_t cells = resolution - 1u;
    bool any = false;
    for (uint32_t cell_row = row > 0 ? row - 1u : 0u; cell_row <= std::min(row, cells - 1u); ++cell_row)
    {
        for (uint32_t cell_column = column > 0 ? column - 1u : 0u; cell_column <= std::min(column, cells - 1u);
             ++cell_column)
        {
            if (!is_cell_hole(splat, cells, cell_column, cell_row))
            {
                return false;
            }
            any = true;
        }
    }
    return any;
}

void assets::terrain_collision_heights(const terrain_heightfield& field,
                                       const image& splat,
                                       const terrain_rect& samples,
                                       float no_collision,
                                       std::span<float> out)
{
    if (samples.empty())
    {
        return;
    }
    const uint32_t width = samples.max_x - samples.min_x;
    const uint32_t resolution = field.valid() ? field.heights->resolution : 0u;
    const float scale = field.height_scale / max_sample;
    std::size_t index = 0;
    for (uint32_t row = samples.min_y; row < samples.max_y; ++row)
    {
        for (uint32_t column = samples.min_x; column < samples.max_x && index < out.size(); ++column, ++index)
        {
            if (column >= resolution || row >= resolution || is_terrain_sample_hole(splat, resolution, column, row))
            {
                out[index] = no_collision;
                continue;
            }
            out[index] = static_cast<float>(field.heights->at(column, row)) * scale;
        }
        index = static_cast<std::size_t>(row - samples.min_y + 1u) * width;
    }
}

assets::terrain_rect assets::terrain_samples_of_texels(const terrain_rect& texels,
                                                       uint32_t resolution,
                                                       uint32_t splat_width,
                                                       uint32_t splat_height) noexcept
{
    if (texels.empty() || resolution < 2 || splat_width == 0 || splat_height == 0)
    {
        return {};
    }
    // A texel reaches the cells whose centres fall on it, and those the
    // samples at their corners.
    const auto cells = static_cast<float>(resolution - 1u);
    const auto to_cells_x = cells / static_cast<float>(splat_width);
    const auto to_cells_y = cells / static_cast<float>(splat_height);
    const auto first = [](float value) { return static_cast<uint32_t>(std::max(std::floor(value) - 1.0f, 0.0f)); };
    const auto last = [resolution](float value)
    { return std::min(static_cast<uint32_t>(std::max(std::ceil(value) + 1.0f, 0.0f)) + 1u, resolution); };
    return terrain_rect{first(static_cast<float>(texels.min_x) * to_cells_x),
                        first(static_cast<float>(texels.min_y) * to_cells_y),
                        last(static_cast<float>(texels.max_x) * to_cells_x),
                        last(static_cast<float>(texels.max_y) * to_cells_y)};
}
