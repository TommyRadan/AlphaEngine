// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file flow_field.hpp
 * @brief Flow fields: from every cell of a grid, the way to one goal that
 *        many agents share.
 *
 * A @ref flow_grid is a square-celled grid over the ground (the XY plane,
 * +Z up), each cell blocked or walkable at a cost; @ref build_flow_field
 * spreads the cost of reaching the goal's cell outward over the walkable
 * cells (Dijkstra over eight neighbours, a diagonal step costing √2 of a
 * straight one and taken only between two walkable sides, so no corner is
 * cut) and points each reachable cell at its neighbour nearest the goal by
 * that cost; the goal's cell points at the goal itself. A thousand agents
 * going to one place then each read one direction from their cell instead
 * of each finding a path.
 *
 * The grid comes from the navigation mesh (crowd_navigation.hpp, with the
 * engine's physics), or from game code, which marks its own cells.
 * The same grid and goal build the same field, its ties broken in a fixed
 * neighbour order. Plain data, device-free.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

#include <core/export.hpp>
#include <core/math/dvec3.hpp>
#include <core/math/vec3.hpp>

namespace runtime::crowd
{
    /** @brief A cell's cost to cross that blocks it. */
    inline constexpr std::uint8_t blocked_cell = 0;

    /** @brief A grid of walkable and blocked cells over the ground. */
    struct ALPHA_API flow_grid
    {
        /** @brief The corner of cell (0, 0) with the least x and y; its z is the ground's height for the agents. */
        core::math::dvec3 origin{};
        /** @brief The side of a cell, in metres. */
        float cell_size{1.0f};
        std::uint32_t width{0};
        std::uint32_t height{0};
        /** @brief Each cell's cost to cross, row by row: @ref blocked_cell, or 1 (open ground) to 255. */
        std::vector<std::uint8_t> costs;

        /** @brief A grid of @p width by @p height open cells. */
        static flow_grid
        open(const core::math::dvec3& origin, float cell_size, std::uint32_t width, std::uint32_t height);

        /** @brief The cell holding @p point, or @c std::nullopt outside the grid. */
        std::optional<std::uint32_t> cell_at(const core::math::dvec3& point) const;

        /** @brief The centre of @p cell, at the grid's height. */
        core::math::dvec3 center_of(std::uint32_t cell) const;

        /** @brief Sets the cost of every cell whose centre lies in the box from @p min to @p max (in x and y). */
        void set_cost(const core::math::dvec3& min, const core::math::dvec3& max, std::uint8_t cost);

        std::size_t cell_count() const noexcept
        {
            return static_cast<std::size_t>(width) * height;
        }
    };

    /** @brief See the file notes. */
    struct ALPHA_API flow_field
    {
        /** @brief The integrated cost of a cell no path reaches. */
        static constexpr std::uint32_t unreachable = 0xFFFFFFFFu;

        flow_grid grid;
        core::math::dvec3 goal{};
        /** @brief The goal's cell, or the grid's cell count when the goal lies off the grid or on a blocked cell. */
        std::uint32_t goal_cell{0};
        /** @brief Each cell's cost to reach the goal (a straight step over open ground is 10), or @ref unreachable. */
        std::vector<std::uint32_t> integration;
        /**
         * @brief Each cell's next cell towards the goal, or itself for the
         *        goal's cell and a cell no path reaches.
         */
        std::vector<std::uint32_t> next;

        /** @brief Whether a path from @p cell reaches the goal. */
        bool reachable(std::uint32_t cell) const noexcept;

        /**
         * @brief The way to go from @p point, of unit length in the XY plane:
         *        towards its cell's next cell's centre, or the goal from the
         *        goal's cell; zero off the grid or on a cell no path reaches.
         */
        core::math::vec3 direction_at(const core::math::dvec3& point) const;
    };

    /** @brief Builds the field of @p grid towards @p goal (see the file notes). */
    ALPHA_API flow_field build_flow_field(const flow_grid& grid, const core::math::dvec3& goal);
} // namespace runtime::crowd
