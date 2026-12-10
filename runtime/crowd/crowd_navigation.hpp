// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file crowd_navigation.hpp
 * @brief The grid of a flow field from the navigation mesh (with the
 *        engine's physics).
 */

#pragma once

#include <core/export.hpp>
#include <core/math/dvec3.hpp>
#include <runtime/crowd/flow_field.hpp>
#include <runtime/navigation/navigation_world.hpp>

namespace runtime::crowd
{
    /**
     * @brief A grid of @p cell_size cells over the box from @p min to
     *        @p max (its x and y; its z is where the ground is looked for),
     *        each cell walkable at the open ground's cost where the point of
     *        @p mesh nearest its centre, on a polygon @p filter keeps, lies
     *        within the cell and between @p min's and @p max's heights, and
     *        blocked elsewhere. The grid's origin is @p min.
     */
    ALPHA_API flow_grid grid_from_navigation(const navigation::world& mesh,
                                             const core::math::dvec3& min,
                                             const core::math::dvec3& max,
                                             float cell_size,
                                             const navigation::query_filter& filter = {});
} // namespace runtime::crowd
