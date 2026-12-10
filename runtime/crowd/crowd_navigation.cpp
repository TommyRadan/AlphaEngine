// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include "runtime/crowd/crowd_navigation.hpp"

#include <algorithm>
#include <cmath>
#include <optional>

namespace runtime::crowd
{
    flow_grid grid_from_navigation(const navigation::world& mesh,
                                   const core::math::dvec3& min,
                                   const core::math::dvec3& max,
                                   float cell_size,
                                   const navigation::query_filter& filter)
    {
        const double size = cell_size > 0.0f ? cell_size : 1.0;
        const auto width = static_cast<std::uint32_t>(std::max(1.0, std::ceil((max.x - min.x) / size)));
        const auto height = static_cast<std::uint32_t>(std::max(1.0, std::ceil((max.y - min.y) / size)));
        flow_grid grid = flow_grid::open(min, static_cast<float>(size), width, height);
        const double middle = 0.5 * (min.z + max.z);
        const double half = 0.5 * size;
        for (std::uint32_t cell = 0; cell < grid.cell_count(); ++cell)
        {
            core::math::dvec3 center = grid.center_of(cell);
            center.z = middle;
            const std::optional<core::math::dvec3> ground = mesh.nearest_point(center, filter);
            const bool walkable = ground && std::abs(ground->x - center.x) <= half &&
                                  std::abs(ground->y - center.y) <= half && ground->z >= min.z && ground->z <= max.z;
            grid.costs[cell] = walkable ? 1 : blocked_cell;
        }
        return grid;
    }
} // namespace runtime::crowd
