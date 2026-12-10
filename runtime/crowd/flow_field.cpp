// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include "runtime/crowd/flow_field.hpp"

#include <array>
#include <cmath>
#include <functional>
#include <queue>
#include <utility>

namespace runtime::crowd
{
    namespace
    {
        struct neighbour
        {
            int dx;
            int dy;
            std::uint32_t step; // the cost of the step over open ground
        };

        // The fixed order ties are broken in: straight steps first.
        constexpr std::array<neighbour, 8> neighbours{{
            {1, 0, 10},
            {-1, 0, 10},
            {0, 1, 10},
            {0, -1, 10},
            {1, 1, 14},
            {-1, 1, 14},
            {1, -1, 14},
            {-1, -1, 14},
        }};

        bool walkable(const flow_grid& grid, int x, int y)
        {
            return x >= 0 && y >= 0 && static_cast<std::uint32_t>(x) < grid.width &&
                   static_cast<std::uint32_t>(y) < grid.height &&
                   grid.costs[static_cast<std::size_t>(y) * grid.width + static_cast<std::size_t>(x)] != blocked_cell;
        }

        // Whether the step from (x, y) by n is allowed: onto a walkable cell, and for a diagonal between two
        // walkable sides.
        bool can_step(const flow_grid& grid, int x, int y, const neighbour& n)
        {
            if (!walkable(grid, x + n.dx, y + n.dy))
            {
                return false;
            }
            return n.dx == 0 || n.dy == 0 || (walkable(grid, x + n.dx, y) && walkable(grid, x, y + n.dy));
        }
    } // namespace

    flow_grid
    flow_grid::open(const core::math::dvec3& origin, float cell_size, std::uint32_t width, std::uint32_t height)
    {
        flow_grid grid;
        grid.origin = origin;
        grid.cell_size = cell_size > 0.0f ? cell_size : 1.0f;
        grid.width = width;
        grid.height = height;
        grid.costs.assign(grid.cell_count(), 1);
        return grid;
    }

    std::optional<std::uint32_t> flow_grid::cell_at(const core::math::dvec3& point) const
    {
        const double x = std::floor((point.x - origin.x) / cell_size);
        const double y = std::floor((point.y - origin.y) / cell_size);
        if (x < 0.0 || y < 0.0 || x >= static_cast<double>(width) || y >= static_cast<double>(height))
        {
            return std::nullopt;
        }
        return static_cast<std::uint32_t>(y) * width + static_cast<std::uint32_t>(x);
    }

    core::math::dvec3 flow_grid::center_of(std::uint32_t cell) const
    {
        const std::uint32_t column = cell % width;
        const std::uint32_t row = cell / width;
        const double x = static_cast<double>(column) + 0.5;
        const double y = static_cast<double>(row) + 0.5;
        return core::math::dvec3{origin.x + x * cell_size, origin.y + y * cell_size, origin.z};
    }

    void flow_grid::set_cost(const core::math::dvec3& min, const core::math::dvec3& max, std::uint8_t cost)
    {
        for (std::uint32_t cell = 0; cell < cell_count(); ++cell)
        {
            const core::math::dvec3 center = center_of(cell);
            if (center.x >= min.x && center.x <= max.x && center.y >= min.y && center.y <= max.y)
            {
                costs[cell] = cost;
            }
        }
    }

    bool flow_field::reachable(std::uint32_t cell) const noexcept
    {
        return cell < integration.size() && integration[cell] != unreachable;
    }

    core::math::vec3 flow_field::direction_at(const core::math::dvec3& point) const
    {
        const std::optional<std::uint32_t> cell = grid.cell_at(point);
        if (!cell || !reachable(*cell))
        {
            return core::math::vec3{0.0f, 0.0f, 0.0f};
        }
        const core::math::dvec3 target = *cell == goal_cell ? goal : grid.center_of(next[*cell]);
        core::math::vec3 way = core::math::relative_to(target, point);
        way.z = 0.0f;
        const float size = std::sqrt(core::math::dot(way, way));
        return size > 1.0e-6f ? way * (1.0f / size) : core::math::vec3{0.0f, 0.0f, 0.0f};
    }

    flow_field build_flow_field(const flow_grid& grid, const core::math::dvec3& goal)
    {
        flow_field field;
        field.grid = grid;
        field.goal = goal;
        const std::size_t count = grid.cell_count();
        field.integration.assign(count, flow_field::unreachable);
        field.next.resize(count);
        for (std::uint32_t cell = 0; cell < count; ++cell)
        {
            field.next[cell] = cell;
        }
        field.goal_cell = static_cast<std::uint32_t>(count);
        const std::optional<std::uint32_t> start = grid.cell_at(goal);
        if (!start || grid.costs[*start] == blocked_cell)
        {
            return field;
        }
        field.goal_cell = *start;

        // Dijkstra outward from the goal; the cost of a step is the cost of the cell stepped from, since an agent
        // walks the way back.
        using entry = std::pair<std::uint32_t, std::uint32_t>; // cost, cell
        std::priority_queue<entry, std::vector<entry>, std::greater<>> open;
        field.integration[*start] = 0;
        open.emplace(0, *start);
        while (!open.empty())
        {
            const auto [cost, cell] = open.top();
            open.pop();
            if (cost != field.integration[cell])
            {
                continue;
            }
            const int x = static_cast<int>(cell % grid.width);
            const int y = static_cast<int>(cell / grid.width);
            for (const neighbour& n : neighbours)
            {
                if (!can_step(grid, x, y, n))
                {
                    continue;
                }
                const std::uint32_t other =
                    static_cast<std::uint32_t>(y + n.dy) * grid.width + static_cast<std::uint32_t>(x + n.dx);
                const std::uint32_t reached = cost + n.step * grid.costs[other];
                if (reached < field.integration[other])
                {
                    field.integration[other] = reached;
                    open.emplace(reached, other);
                }
            }
        }

        // Each reachable cell points at the neighbour of least cost it can step to.
        for (std::uint32_t cell = 0; cell < count; ++cell)
        {
            if (field.integration[cell] == flow_field::unreachable || cell == field.goal_cell)
            {
                continue;
            }
            const int x = static_cast<int>(cell % grid.width);
            const int y = static_cast<int>(cell / grid.width);
            std::uint32_t best = field.integration[cell];
            for (const neighbour& n : neighbours)
            {
                if (!can_step(grid, x, y, n))
                {
                    continue;
                }
                const std::uint32_t other =
                    static_cast<std::uint32_t>(y + n.dy) * grid.width + static_cast<std::uint32_t>(x + n.dx);
                if (field.integration[other] < best)
                {
                    best = field.integration[other];
                    field.next[cell] = other;
                }
            }
        }
        return field;
    }
} // namespace runtime::crowd
