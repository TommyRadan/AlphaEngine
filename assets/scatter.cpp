// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <assets/scatter.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <string>

#include <core/math/constants.hpp>
#include <core/math/vec2.hpp>

namespace
{
    // The finest grid a rule lays, so a rule of a tiny spacing cannot ask
    // for billions of cells.
    constexpr float min_spacing = 0.1f;

    constexpr std::array<char, 4> magic{'A', 'S', 'C', 'T'};
    constexpr uint32_t format_version = 1;
    constexpr std::size_t floats_per_placement = 8;
    constexpr std::size_t header_bytes = 12;

    float spacing_of(const assets::scatter_rule& rule) noexcept
    {
        return std::max(rule.spacing, min_spacing);
    }

    // A well-mixed 32-bit hash (the "lowbias32" finaliser).
    uint32_t mix(uint32_t value) noexcept
    {
        value ^= value >> 16u;
        value *= 0x7feb352dU;
        value ^= value >> 15u;
        value *= 0x846ca68bU;
        value ^= value >> 16u;
        return value;
    }

    // The @p index-th random value of the cell (@p column, @p row), in [0, 1).
    float cell_random(uint32_t seed, uint32_t column, uint32_t row, uint32_t index) noexcept
    {
        const uint32_t hash = mix(seed ^ mix(column ^ mix(row ^ mix(index + 0x9e3779b9U))));
        return static_cast<float>(hash >> 8u) * (1.0f / 16777216.0f);
    }

    // The texel of @p map under the texture coordinate @p uv, nearest, clamped to the map.
    assets::color texel_at(const assets::image& map, const core::math::vec2& uv) noexcept
    {
        const uint32_t width = map.get_width();
        const uint32_t height = map.get_height();
        const auto column = static_cast<uint32_t>(std::clamp(uv.x * static_cast<float>(width), 0.0f, width - 1.0f));
        const auto row = static_cast<uint32_t>(std::clamp(uv.y * static_cast<float>(height), 0.0f, height - 1.0f));
        return map.get_pixel(column, row);
    }

    bool has_pixels(const assets::image* map) noexcept
    {
        return map != nullptr && map->get_width() > 0 && map->get_height() > 0;
    }

    void put_u32(std::vector<std::byte>& out, uint32_t value)
    {
        for (uint32_t shift = 0; shift < 32u; shift += 8u)
        {
            out.push_back(static_cast<std::byte>((value >> shift) & 0xFFu));
        }
    }

    uint32_t get_u32(std::span<const std::byte> bytes, std::size_t offset) noexcept
    {
        uint32_t value = 0;
        for (uint32_t i = 0; i < 4u; ++i)
        {
            value |= static_cast<uint32_t>(bytes[offset + i]) << (8u * i);
        }
        return value;
    }
} // namespace

uint32_t assets::scatter_grid_size(const scatter_rule& rule, const terrain_heightfield& field) noexcept
{
    if (!field.valid())
    {
        return 0;
    }
    return static_cast<uint32_t>(std::ceil(field.size / spacing_of(rule)));
}

assets::scatter_cells_rect assets::scatter_cells_over(
    const scatter_rule& rule, const terrain_heightfield& field, float min_x, float min_y, float max_x, float max_y)
{
    const uint32_t cells = scatter_grid_size(rule, field);
    if (cells == 0 || max_x < min_x || max_y < min_y)
    {
        return {};
    }
    const float half = field.size * 0.5f;
    const float spacing = spacing_of(rule);
    // A point's height reads the samples of its cell, a sample spacing
    // away, and its normal the heights a spacing to either side of it.
    const float reach = 2.0f * field.spacing();
    const auto column = [&](float x) { return (x + half) / spacing; };
    const auto row = [&](float y) { return (half - y) / spacing; };
    const auto clamp_cell = [cells](float value)
    { return static_cast<uint32_t>(std::clamp(value, 0.0f, static_cast<float>(cells))); };

    scatter_cells_rect rect;
    rect.min_x = clamp_cell(std::floor(column(min_x - reach)));
    rect.max_x = clamp_cell(std::floor(column(max_x + reach)) + 1.0f);
    rect.min_y = clamp_cell(std::floor(row(max_y + reach)));
    rect.max_y = clamp_cell(std::floor(row(min_y - reach)) + 1.0f);
    return rect;
}

assets::scatter_cells_rect assets::scatter_cells_of_samples(const scatter_rule& rule,
                                                            const terrain_heightfield& field,
                                                            uint32_t min_column,
                                                            uint32_t min_row,
                                                            uint32_t max_column,
                                                            uint32_t max_row)
{
    if (!field.valid() || max_column <= min_column || max_row <= min_row)
    {
        return {};
    }
    const float half = field.size * 0.5f;
    const float step = field.spacing();
    const float min_x = -half + static_cast<float>(min_column) * step;
    const float max_x = -half + static_cast<float>(max_column - 1u) * step;
    const float max_y = half - static_cast<float>(min_row) * step;
    const float min_y = half - static_cast<float>(max_row - 1u) * step;
    return scatter_cells_over(rule, field, min_x, min_y, max_x, max_y);
}

void assets::scatter_cells(const scatter_surface& surface,
                           const scatter_rule& rule,
                           const scatter_cells_rect& cells,
                           std::vector<scatter_placement>& out)
{
    const terrain_heightfield& field = surface.field;
    const uint32_t grid = scatter_grid_size(rule, field);
    if (grid == 0 || cells.empty())
    {
        return;
    }
    const float half = field.size * 0.5f;
    const float spacing = spacing_of(rule);
    const float jitter = std::clamp(rule.jitter, 0.0f, 1.0f);
    const bool splat = has_pixels(surface.splat);
    const bool mask = has_pixels(surface.mask);
    const core::math::vec4& layers = rule.layer_weights;
    const float even_layers = (layers.x + layers.y + layers.z + layers.w) * 0.25f;
    const float min_slope = rule.min_slope * (core::math::pi / 180.0f);
    const float max_slope = rule.max_slope * (core::math::pi / 180.0f);

    for (uint32_t row = cells.min_y; row < std::min(cells.max_y, grid); ++row)
    {
        for (uint32_t column = cells.min_x; column < std::min(cells.max_x, grid); ++column)
        {
            // Every value is drawn whether it is used or not, so a choice
            // never shifts what the next one gets.
            const float offset_x = cell_random(rule.seed, column, row, 0) * 2.0f - 1.0f;
            const float offset_y = cell_random(rule.seed, column, row, 1) * 2.0f - 1.0f;
            const float keep = cell_random(rule.seed, column, row, 2);
            const float turn = cell_random(rule.seed, column, row, 3);
            const float size = cell_random(rule.seed, column, row, 4);

            const float x = -half + (static_cast<float>(column) + 0.5f + offset_x * jitter * 0.5f) * spacing;
            const float y = half - (static_cast<float>(row) + 0.5f + offset_y * jitter * 0.5f) * spacing;
            if (!field.contains(x, y))
            {
                continue;
            }
            const core::math::vec2 uv = field.uv(x, y);

            float chance = std::clamp(rule.density, 0.0f, 1.0f);
            if (splat)
            {
                const color texel = texel_at(*surface.splat, uv);
                if (is_terrain_hole(texel))
                {
                    continue;
                }
                const float total = static_cast<float>(texel.r) + static_cast<float>(texel.g) +
                                    static_cast<float>(texel.b) + static_cast<float>(texel.a);
                chance *= (static_cast<float>(texel.r) * layers.x + static_cast<float>(texel.g) * layers.y +
                           static_cast<float>(texel.b) * layers.z + static_cast<float>(texel.a) * layers.w) /
                          total;
            }
            else
            {
                chance *= even_layers;
            }
            if (mask)
            {
                chance *= static_cast<float>(texel_at(*surface.mask, uv).r) / 255.0f;
            }
            if (!(keep < chance))
            {
                continue;
            }

            const float height = field.height(x, y);
            if (height < rule.min_height || height > rule.max_height)
            {
                continue;
            }
            const core::math::vec3 normal = field.normal(x, y);
            const float slope = std::acos(std::clamp(normal.z, -1.0f, 1.0f));
            if (slope < min_slope || slope > max_slope)
            {
                continue;
            }

            scatter_placement placement;
            placement.position = core::math::vec3{x, y, height - rule.sink};
            placement.normal = normal;
            placement.yaw = rule.random_yaw ? turn * core::math::two_pi : 0.0f;
            placement.scale = rule.min_scale + (rule.max_scale - rule.min_scale) * size;
            out.push_back(placement);
        }
    }
}

std::vector<assets::scatter_placement> assets::scatter(const scatter_surface& surface, const scatter_rule& rule)
{
    std::vector<scatter_placement> placements;
    const uint32_t grid = scatter_grid_size(rule, surface.field);
    scatter_cells(surface, rule, scatter_cells_rect{0, 0, grid, grid}, placements);
    return placements;
}

std::vector<assets::scatter_placement> assets::scatter_by_chunks(const scatter_surface& surface,
                                                                 const scatter_rule& rule)
{
    std::vector<scatter_placement> placements;
    const uint32_t grid = scatter_grid_size(rule, surface.field);
    for (uint32_t y = 0; y < grid; y += scatter_chunk_cells)
    {
        for (uint32_t x = 0; x < grid; x += scatter_chunk_cells)
        {
            scatter_cells(surface,
                          rule,
                          scatter_cells_rect{
                              x, y, std::min(x + scatter_chunk_cells, grid), std::min(y + scatter_chunk_cells, grid)},
                          placements);
        }
    }
    return placements;
}

core::math::mat4 assets::scatter_transform(const scatter_placement& placement, float align_to_normal) noexcept
{
    const core::math::vec3 z_axis{0.0f, 0.0f, 1.0f};
    core::math::mat4 transform = core::math::translate(placement.position);
    const float lean = std::clamp(align_to_normal, 0.0f, 1.0f);
    if (lean > 0.0f)
    {
        const core::math::vec3 up = core::math::normalize(core::math::lerp(z_axis, placement.normal, lean));
        const core::math::vec3 axis = core::math::cross(z_axis, up);
        const float sine = core::math::length(axis);
        if (sine > 1.0e-6f)
        {
            transform = transform * core::math::rotate(std::atan2(sine, up.z), axis * (1.0f / sine));
        }
    }
    if (placement.yaw != 0.0f)
    {
        transform = transform * core::math::rotate(placement.yaw, z_axis);
    }
    return transform * core::math::scale(core::math::vec3{placement.scale, placement.scale, placement.scale});
}

std::vector<std::byte> assets::encode_scatter_placements(std::span<const scatter_placement> placements)
{
    std::vector<std::byte> bytes;
    bytes.reserve(header_bytes + placements.size() * floats_per_placement * 4u);
    for (const char letter : magic)
    {
        bytes.push_back(static_cast<std::byte>(letter));
    }
    put_u32(bytes, format_version);
    put_u32(bytes, static_cast<uint32_t>(placements.size()));
    for (const scatter_placement& placement : placements)
    {
        const std::array<float, floats_per_placement> values{placement.position.x,
                                                             placement.position.y,
                                                             placement.position.z,
                                                             placement.normal.x,
                                                             placement.normal.y,
                                                             placement.normal.z,
                                                             placement.yaw,
                                                             placement.scale};
        for (const float value : values)
        {
            put_u32(bytes, std::bit_cast<uint32_t>(value));
        }
    }
    return bytes;
}

std::optional<std::vector<assets::scatter_placement>>
assets::decode_scatter_placements(std::span<const std::byte> bytes, std::string& error)
{
    if (bytes.size() < header_bytes ||
        !std::equal(magic.begin(),
                    magic.end(),
                    bytes.begin(),
                    [](char letter, std::byte byte) { return static_cast<std::byte>(letter) == byte; }))
    {
        error = "not a scatter placements file";
        return std::nullopt;
    }
    const uint32_t version = get_u32(bytes, 4);
    if (version != format_version)
    {
        error = "unsupported scatter placements version " + std::to_string(version);
        return std::nullopt;
    }
    const uint32_t count = get_u32(bytes, 8);
    const std::size_t stride = floats_per_placement * 4u;
    if ((bytes.size() - header_bytes) / stride < count || bytes.size() != header_bytes + count * stride)
    {
        error = "scatter placements file of " + std::to_string(bytes.size()) + " bytes does not hold " +
                std::to_string(count) + " placements";
        return std::nullopt;
    }
    std::vector<scatter_placement> placements(count);
    std::size_t offset = header_bytes;
    const auto next = [&]()
    {
        const float value = std::bit_cast<float>(get_u32(bytes, offset));
        offset += 4u;
        return value;
    };
    for (scatter_placement& placement : placements)
    {
        placement.position.x = next();
        placement.position.y = next();
        placement.position.z = next();
        placement.normal.x = next();
        placement.normal.y = next();
        placement.normal.z = next();
        placement.yaw = next();
        placement.scale = next();
    }
    return placements;
}
