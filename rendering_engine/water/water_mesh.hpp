// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file water_mesh.hpp
 * @brief The grids a water surface is drawn on: the still surface, flat in
 *        its XY plane, which the water material's vertex stage moves by
 *        the waves (water_material.hpp).
 *
 * Every vertex is a @c vertex_position_uv_normal record facing +Z, whose
 * texture coordinate's @c x holds the grid's spacing around it, in metres,
 * by which the vertex stage leaves out the waves too short for it. The
 * bounds of each take in how far the waves move it (@ref water_wave_reach).
 * Device-free, so a test can build one.
 */

#pragma once

#include <cstdint>

#include <assets/mesh_data.hpp>
#include <core/export.hpp>
#include <core/math/vec2.hpp>

namespace rendering_engine
{
    /** @brief The most cells a side of a lake's grid is split into. */
    inline constexpr uint32_t water_lake_max_cells = 256;

    /** @brief The cells from an ocean's grid's centre to each of its edges. */
    inline constexpr uint32_t water_ocean_half_cells = 64;

    /**
     * @brief A lake's grid: @p size metres across in X and Y, centred on
     *        the origin, in square-ish cells of about @p cell_size metres
     *        (at most @ref water_lake_max_cells a side), its bounds grown
     *        by @p reach, the waves' horizontal (x) and vertical (y)
     *        reach. Empty for a size or cell size that is not positive.
     */
    ALPHA_API assets::mesh_data
    build_water_lake_grid(const core::math::vec2& size, float cell_size, const core::math::vec2& reach);

    /**
     * @brief An ocean's grid: @p side metres across, centred on the origin,
     *        where it is drawn around the viewer (water_renderer.hpp), its
     *        cells @p cell_size metres at the centre and growing towards
     *        its edges, as the viewer sees less of each, with
     *        @ref water_ocean_half_cells from the centre to each edge; its
     *        bounds grown by @p reach as a lake's are. Empty for a side or
     *        cell size that is not positive.
     */
    ALPHA_API assets::mesh_data build_water_ocean_grid(float side, float cell_size, const core::math::vec2& reach);
} // namespace rendering_engine
