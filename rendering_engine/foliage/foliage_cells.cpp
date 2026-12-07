// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/foliage/foliage_cells.hpp>

#include <algorithm>
#include <cmath>
#include <utility>

#include <core/profiler.hpp>

namespace rendering_engine
{
    namespace
    {
        // A type's box as a plant of it stands: a disc about its origin, as
        // wide as the box reaches from it across X and Y however the plant is
        // turned, from the box's bottom to its top.
        struct plant_extent
        {
            float radius{0.0f};
            float bottom{0.0f};
            float top{0.0f};
        };

        plant_extent extent_of(const core::math::aabb& box) noexcept
        {
            const float x = std::max(std::abs(box.min.x), std::abs(box.max.x));
            const float y = std::max(std::abs(box.min.y), std::abs(box.max.y));
            return plant_extent{std::sqrt(x * x + y * y), box.min.z, box.max.z};
        }

        // The cell key of a plant: its type, then its row and column, each
        // offset to be unsigned, so the keys sort as the cells are ordered.
        uint64_t cell_key(uint32_t type, int32_t row, int32_t column) noexcept
        {
            constexpr uint32_t offset = 1u << 23u;
            constexpr uint32_t mask = (1u << 24u) - 1u;
            return (static_cast<uint64_t>(type & 0xFFFFu) << 48u) |
                   (static_cast<uint64_t>((static_cast<uint32_t>(row) + offset) & mask) << 24u) |
                   static_cast<uint64_t>((static_cast<uint32_t>(column) + offset) & mask);
        }

        // The squared distance from @p point to the nearest point of @p box.
        float distance_squared(const core::math::aabb& box, const core::math::vec3& point) noexcept
        {
            const float dx = std::max({box.min.x - point.x, 0.0f, point.x - box.max.x});
            const float dy = std::max({box.min.y - point.y, 0.0f, point.y - box.max.y});
            const float dz = std::max({box.min.z - point.z, 0.0f, point.z - box.max.z});
            return dx * dx + dy * dy + dz * dz;
        }
    } // namespace

    uint8_t select_foliage_level(float distance, const foliage_lod_distances& lods, uint8_t previous) noexcept
    {
        const uint32_t levels = std::clamp(lods.levels, 1u, foliage_max_levels);
        const float hysteresis = std::clamp(lods.hysteresis, 0.0f, 0.5f);
        // The current level, the boundaries below which a cell has to come
        // nearer than by the hysteresis to cross, and those at or above
        // which it has to go further.
        const uint32_t current = previous == foliage_culled ? levels : std::min<uint32_t>(previous, levels);
        uint32_t level = 0;
        float boundary = 0.0f;
        for (uint32_t i = 0; i < levels; ++i)
        {
            // Level i gives way to level i + 1 (or to nothing, after the
            // last) at this distance, kept ascending.
            const float at = i + 1 < levels ? lods.switch_distance[i] : lods.cull_distance;
            boundary = std::max(boundary, at);
            const float crossed = boundary * (i < current ? 1.0f - hysteresis : 1.0f + hysteresis);
            if (distance > crossed)
            {
                level = i + 1;
            }
        }
        return level >= levels ? foliage_culled : static_cast<uint8_t>(level);
    }

    void foliage_cell_grid::build(std::span<const assets::foliage_instance> instances,
                                  std::span<const core::math::aabb> type_bounds,
                                  float cell_size)
    {
        PROFILE_SCOPE("foliage_cell_grid::build");
        clear();
        if (!(cell_size > 0.0f))
        {
            return;
        }
        m_cell_size = cell_size;

        std::vector<plant_extent> extents;
        extents.reserve(type_bounds.size());
        for (const core::math::aabb& box : type_bounds)
        {
            extents.push_back(extent_of(box));
        }

        // Each plant's cell key beside its index, sorted by key: a stable
        // sort, so plants keep their order within a cell.
        std::vector<std::pair<uint64_t, uint32_t>> keyed;
        keyed.reserve(instances.size());
        const float inverse = 1.0f / cell_size;
        for (std::size_t i = 0; i < instances.size(); ++i)
        {
            const assets::foliage_instance& plant = instances[i];
            if (plant.type >= extents.size())
            {
                continue;
            }
            const auto column = static_cast<int32_t>(std::floor(plant.position.x * inverse));
            const auto row = static_cast<int32_t>(std::floor(plant.position.y * inverse));
            keyed.emplace_back(cell_key(plant.type, row, column), static_cast<uint32_t>(i));
        }
        std::stable_sort(
            keyed.begin(), keyed.end(), [](const auto& left, const auto& right) { return left.first < right.first; });

        m_order.reserve(keyed.size());
        for (std::size_t i = 0; i < keyed.size(); ++i)
        {
            const uint32_t index = keyed[i].second;
            const assets::foliage_instance& plant = instances[index];
            const plant_extent& extent = extents[plant.type];
            const float scale = std::abs(plant.scale);
            const float radius = extent.radius * scale;
            const core::math::aabb box{
                core::math::vec3{plant.position.x - radius,
                                 plant.position.y - radius,
                                 plant.position.z + std::min(extent.bottom * plant.scale, extent.top * plant.scale)},
                core::math::vec3{plant.position.x + radius,
                                 plant.position.y + radius,
                                 plant.position.z + std::max(extent.bottom * plant.scale, extent.top * plant.scale)}};
            if (i == 0 || keyed[i].first != keyed[i - 1].first)
            {
                foliage_cell cell{};
                cell.column = static_cast<int32_t>(std::floor(plant.position.x * inverse));
                cell.row = static_cast<int32_t>(std::floor(plant.position.y * inverse));
                cell.type = plant.type;
                cell.first = static_cast<uint32_t>(m_order.size());
                cell.bounds = box;
                m_cells.push_back(cell);
            }
            else
            {
                m_cells.back().bounds = core::math::merge(m_cells.back().bounds, box);
            }
            ++m_cells.back().count;
            m_order.push_back(index);
        }
    }

    void foliage_cell_grid::clear() noexcept
    {
        m_cell_size = 0.0f;
        m_cells.clear();
        m_order.clear();
    }

    foliage_selection select_foliage_cells(std::span<const foliage_cell> cells,
                                           std::span<const foliage_lod_distances> types,
                                           const core::math::vec3& viewer,
                                           std::span<uint8_t> levels)
    {
        PROFILE_SCOPE("select_foliage_cells");
        foliage_selection selection{};
        const std::size_t count = std::min(cells.size(), levels.size());
        for (std::size_t i = 0; i < count; ++i)
        {
            const foliage_cell& cell = cells[i];
            uint8_t level = foliage_culled;
            if (cell.type < types.size())
            {
                const float distance = std::sqrt(distance_squared(cell.bounds, viewer));
                level = select_foliage_level(distance, types[cell.type], levels[i]);
            }
            levels[i] = level;
            if (level == foliage_culled)
            {
                ++selection.cells_culled;
                selection.instances_culled += cell.count;
            }
            else
            {
                ++selection.cells_drawn;
                selection.instances_drawn += cell.count;
                selection.instances_per_level[level] += cell.count;
            }
        }
        return selection;
    }
} // namespace rendering_engine
