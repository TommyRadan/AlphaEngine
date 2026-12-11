// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/terrain/terrain_lod.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>

namespace
{
    // The deepest a terrain's tree goes: 2^16 tiles along a side.
    constexpr uint32_t max_depth = 16;

    // The distance from @p point to @p box, 0 inside it.
    float distance_to(const core::math::vec3& point, const core::math::aabb& box)
    {
        const float dx = std::max({box.min.x - point.x, 0.0f, point.x - box.max.x});
        const float dy = std::max({box.min.y - point.y, 0.0f, point.y - box.max.y});
        const float dz = std::max({box.min.z - point.z, 0.0f, point.z - box.max.z});
        return std::sqrt(dx * dx + dy * dy + dz * dz);
    }

    struct selector
    {
        const rendering_engine::terrain_quadtree& tree;
        core::math::vec3 viewer;
        float lod_distance;
        std::span<const uint64_t> previously_split;
        rendering_engine::terrain_selection& out;

        void visit(const rendering_engine::terrain_tile_key& key)
        {
            if (key.level < tree.depth())
            {
                const float threshold = lod_distance * tree.tile_extent(key.level);
                const float distance = distance_to(viewer, tree.bounds(key));
                const bool was_split =
                    std::binary_search(previously_split.begin(), previously_split.end(), key.packed());
                if (distance < threshold ||
                    (was_split && distance < threshold * rendering_engine::terrain_lod_hysteresis))
                {
                    out.split.push_back(key.packed());
                    const uint32_t level = key.level + 1u;
                    const uint32_t x = key.x * 2u;
                    const uint32_t y = key.y * 2u;
                    visit({level, x, y});
                    visit({level, x + 1u, y});
                    visit({level, x, y + 1u});
                    visit({level, x + 1u, y + 1u});
                    return;
                }
            }
            out.tiles.push_back(key);
        }
    };
} // namespace

rendering_engine::terrain_quadtree::terrain_quadtree(const assets::terrain_heightfield& field, uint32_t tile_quads)
{
    if (!field.valid())
    {
        return;
    }
    m_size = field.size;
    m_joined_edges = field.joined_edges;
    m_tile_quads = std::max(tile_quads, 1u);
    const uint32_t cells = field.heights->resolution - 1u;
    while (m_depth < max_depth && (static_cast<uint64_t>(m_tile_quads) << m_depth) < cells)
    {
        ++m_depth;
    }

    m_ranges.resize(m_depth + 1u);
    const uint32_t leaves = 1u << m_depth;
    std::vector<std::pair<float, float>>& leaf_level = m_ranges[m_depth];
    leaf_level.resize(static_cast<std::size_t>(leaves) * leaves);
    for (uint32_t y = 0; y < leaves; ++y)
    {
        for (uint32_t x = 0; x < leaves; ++x)
        {
            leaf_level[static_cast<std::size_t>(y) * leaves + x] = leaf_range(field, x, y);
        }
    }
    for (uint32_t level = m_depth; level-- > 0;)
    {
        const uint32_t side = 1u << level;
        const std::vector<std::pair<float, float>>& below = m_ranges[level + 1u];
        std::vector<std::pair<float, float>>& nodes = m_ranges[level];
        nodes.resize(static_cast<std::size_t>(side) * side);
        for (uint32_t y = 0; y < side; ++y)
        {
            for (uint32_t x = 0; x < side; ++x)
            {
                std::pair<float, float> range{std::numeric_limits<float>::max(), std::numeric_limits<float>::lowest()};
                for (const auto& [cx, cy] : std::array<std::pair<uint32_t, uint32_t>, 4>{
                         {{2u * x, 2u * y}, {2u * x + 1u, 2u * y}, {2u * x, 2u * y + 1u}, {2u * x + 1u, 2u * y + 1u}}})
                {
                    const std::pair<float, float>& child = below[static_cast<std::size_t>(cy) * side * 2u + cx];
                    range.first = std::min(range.first, child.first);
                    range.second = std::max(range.second, child.second);
                }
                nodes[static_cast<std::size_t>(y) * side + x] = range;
            }
        }
    }
}

void rendering_engine::terrain_quadtree::refresh(const assets::terrain_heightfield& field,
                                                 const assets::terrain_rect& samples)
{
    if (empty() || !field.valid() || samples.empty())
    {
        return;
    }
    // The leaves whose squares reach the samples, a leaf to either side
    // included for samples on a border: columns along +X, the tree's rows
    // along +Y while the heightmap's run along -Y.
    const float spacing = field.spacing();
    const float extent = tile_extent(m_depth);
    const auto last_sample = static_cast<float>(field.heights->resolution - 1u);
    const auto leaves = static_cast<int64_t>(1u) << m_depth;
    const auto leaf_of = [&](float metres)
    { return std::clamp(static_cast<int64_t>(std::floor(metres / extent)), int64_t{0}, leaves - 1); };
    int64_t first_x = std::max(leaf_of(static_cast<float>(samples.min_x) * spacing) - 1, int64_t{0});
    int64_t last_x = std::min(leaf_of(static_cast<float>(samples.max_x - 1u) * spacing) + 1, leaves - 1);
    int64_t first_y =
        std::max(leaf_of((last_sample - static_cast<float>(samples.max_y - 1u)) * spacing) - 1, int64_t{0});
    int64_t last_y = std::min(leaf_of((last_sample - static_cast<float>(samples.min_y)) * spacing) + 1, leaves - 1);

    std::vector<std::pair<float, float>>& leaf_level = m_ranges[m_depth];
    for (int64_t y = first_y; y <= last_y; ++y)
    {
        for (int64_t x = first_x; x <= last_x; ++x)
        {
            leaf_level[static_cast<std::size_t>(y * leaves + x)] =
                leaf_range(field, static_cast<uint32_t>(x), static_cast<uint32_t>(y));
        }
    }
    for (uint32_t level = m_depth; level-- > 0;)
    {
        first_x /= 2;
        last_x /= 2;
        first_y /= 2;
        last_y /= 2;
        const auto side = static_cast<int64_t>(1u) << level;
        const std::vector<std::pair<float, float>>& below = m_ranges[level + 1u];
        std::vector<std::pair<float, float>>& nodes = m_ranges[level];
        for (int64_t y = first_y; y <= last_y; ++y)
        {
            for (int64_t x = first_x; x <= last_x; ++x)
            {
                std::pair<float, float> range{std::numeric_limits<float>::max(), std::numeric_limits<float>::lowest()};
                for (const auto& [cx, cy] : std::array<std::pair<int64_t, int64_t>, 4>{
                         {{2 * x, 2 * y}, {2 * x + 1, 2 * y}, {2 * x, 2 * y + 1}, {2 * x + 1, 2 * y + 1}}})
                {
                    const std::pair<float, float>& child = below[static_cast<std::size_t>(cy * side * 2 + cx)];
                    range.first = std::min(range.first, child.first);
                    range.second = std::max(range.second, child.second);
                }
                nodes[static_cast<std::size_t>(y * side + x)] = range;
            }
        }
    }
}

bool rendering_engine::terrain_quadtree::covers(const terrain_tile_key& key,
                                                const assets::terrain_rect& samples,
                                                uint32_t resolution) const noexcept
{
    if (empty() || samples.empty() || resolution < 2 || key.level > m_depth)
    {
        return false;
    }
    // Both in metres from the terrain's -X and -Y edges.
    const float spacing = m_size / static_cast<float>(resolution - 1u);
    const float extent = tile_extent(key.level);
    const float tile_min_x = extent * static_cast<float>(key.x);
    const float tile_min_y = extent * static_cast<float>(key.y);
    const auto last = static_cast<float>(resolution - 1u);
    const float min_x = static_cast<float>(samples.min_x) * spacing;
    const float max_x = static_cast<float>(samples.max_x - 1u) * spacing;
    const float min_y = (last - static_cast<float>(samples.max_y - 1u)) * spacing;
    const float max_y = (last - static_cast<float>(samples.min_y)) * spacing;
    return min_x <= tile_min_x + extent && max_x >= tile_min_x && min_y <= tile_min_y + extent && max_y >= tile_min_y;
}

std::pair<float, float>
rendering_engine::terrain_quadtree::leaf_range(const assets::terrain_heightfield& field, uint32_t x, uint32_t y) const
{
    // The heightmap samples under the leaf's square, its border included:
    // columns run along +X from the -X edge, rows along -Y from the +Y edge.
    const float extent = tile_extent(m_depth);
    const float spacing = field.spacing();
    const float half = m_size * 0.5f;
    const float min_x = -half + extent * static_cast<float>(x);
    const float max_y = -half + extent * static_cast<float>(y + 1u);
    const float last = static_cast<float>(field.heights->resolution - 1u);
    const auto first_column = static_cast<uint32_t>(std::clamp(std::floor((min_x + half) / spacing), 0.0f, last));
    const auto last_column =
        static_cast<uint32_t>(std::clamp(std::ceil((min_x + extent + half) / spacing), 0.0f, last));
    const auto first_row = static_cast<uint32_t>(std::clamp(std::floor((half - max_y) / spacing), 0.0f, last));
    const auto last_row = static_cast<uint32_t>(std::clamp(std::ceil((half - max_y + extent) / spacing), 0.0f, last));
    uint16_t lowest = std::numeric_limits<uint16_t>::max();
    uint16_t highest = 0;
    for (uint32_t row = first_row; row <= last_row; ++row)
    {
        for (uint32_t column = first_column; column <= last_column; ++column)
        {
            const uint16_t sample = field.heights->at(column, row);
            lowest = std::min(lowest, sample);
            highest = std::max(highest, sample);
        }
    }
    const float scale = field.height_scale / 65535.0f;
    const float a = static_cast<float>(lowest) * scale;
    const float b = static_cast<float>(highest) * scale;
    // A negative height scale turns the terrain over.
    return {std::min(a, b), std::max(a, b)};
}

float rendering_engine::terrain_quadtree::tile_extent(uint32_t level) const noexcept
{
    return m_size / static_cast<float>(1u << std::min(level, max_depth));
}

std::pair<float, float> rendering_engine::terrain_quadtree::height_range(const terrain_tile_key& key) const noexcept
{
    if (key.level >= m_ranges.size())
    {
        return {0.0f, 0.0f};
    }
    const uint32_t side = 1u << key.level;
    if (key.x >= side || key.y >= side)
    {
        return {0.0f, 0.0f};
    }
    return m_ranges[key.level][static_cast<std::size_t>(key.y) * side + key.x];
}

core::math::aabb rendering_engine::terrain_quadtree::bounds(const terrain_tile_key& key) const noexcept
{
    const float extent = tile_extent(key.level);
    const float half = m_size * 0.5f;
    const float min_x = -half + extent * static_cast<float>(key.x);
    const float min_y = -half + extent * static_cast<float>(key.y);
    const auto [lowest, highest] = height_range(key);
    return core::math::aabb{core::math::vec3{min_x, min_y, lowest},
                            core::math::vec3{min_x + extent, min_y + extent, highest}};
}

assets::terrain_tile rendering_engine::terrain_quadtree::tile(const terrain_tile_key& key) const noexcept
{
    const float extent = tile_extent(key.level);
    const float half = m_size * 0.5f;
    const auto [lowest, highest] = height_range(key);
    assets::terrain_tile tile{};
    tile.min_x = -half + extent * static_cast<float>(key.x);
    tile.min_y = -half + extent * static_cast<float>(key.y);
    tile.extent = extent;
    tile.quads = m_tile_quads;
    tile.skirt = (highest - lowest) + extent * 0.01f;
    const uint32_t last = (1u << key.level) - 1u;
    tile.skirt_edges = 0;
    if (key.x > 0 || (m_joined_edges & assets::terrain_edge::west) != 0u)
    {
        tile.skirt_edges |= assets::terrain_edge::west;
    }
    if (key.x < last || (m_joined_edges & assets::terrain_edge::east) != 0u)
    {
        tile.skirt_edges |= assets::terrain_edge::east;
    }
    if (key.y > 0 || (m_joined_edges & assets::terrain_edge::south) != 0u)
    {
        tile.skirt_edges |= assets::terrain_edge::south;
    }
    if (key.y < last || (m_joined_edges & assets::terrain_edge::north) != 0u)
    {
        tile.skirt_edges |= assets::terrain_edge::north;
    }
    return tile;
}

rendering_engine::terrain_selection rendering_engine::select_terrain_tiles(const terrain_quadtree& tree,
                                                                           const core::math::vec3& viewer,
                                                                           float lod_distance,
                                                                           std::span<const uint64_t> previously_split)
{
    terrain_selection selection;
    if (tree.empty())
    {
        return selection;
    }
    selector{tree, viewer, std::max(lod_distance, 0.0f), previously_split, selection}.visit({0, 0, 0});
    std::sort(selection.split.begin(), selection.split.end());
    return selection;
}
