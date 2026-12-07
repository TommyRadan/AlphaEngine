// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file foliage_cells.hpp
 * @brief A foliage layer's plants bucketed into square cells of a grid, and
 *        the level of detail each cell is drawn at from a viewer.
 *
 * A layer may hold a million plants; it is drawn a cell at a time, each
 * cell's plants of one type in one instanced draw (foliage_renderer.hpp).
 * @ref foliage_cell_grid buckets the plants, and
 * @ref select_foliage_cells picks, for every cell, the level of detail its
 * type draws it at by the distance from the viewer to the nearest point of
 * its bounds, or culls it past its type's draw distance. Device-free, so
 * the unit tests check the bucketing and the picking alone.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include <assets/foliage.hpp>
#include <core/export.hpp>
#include <core/math/aabb.hpp>
#include <core/math/vec3.hpp>

namespace rendering_engine
{
    /** @brief The most levels of detail a type of plant is drawn at. */
    inline constexpr uint32_t foliage_max_levels = 4;

    /** @brief The level of a cell that is not drawn. */
    inline constexpr uint8_t foliage_culled = 0xff;

    /**
     * @brief How far each level of detail of one type of plant is drawn.
     *
     * Level 0 is drawn nearest, up to @c switch_distance[0] metres, level 1
     * up to @c switch_distance[1], and so on; the last of the @ref levels
     * is drawn up to @ref cull_distance, past which nothing is. A cell
     * crosses a distance only once it is @ref hysteresis of that distance
     * beyond it, so a viewer standing on it does not flip the cell back and
     * forth.
     */
    struct foliage_lod_distances
    {
        /** @brief The levels drawn, from 1 to @ref foliage_max_levels. */
        uint32_t levels{1};

        /** @brief The distance, in metres, at which each level after the first takes over: ascending. */
        std::array<float, foliage_max_levels - 1> switch_distance{};

        /** @brief The distance, in metres, past which nothing of the type is drawn. */
        float cull_distance{150.0f};

        /** @brief The fraction of a distance a cell has to pass it by before it changes level. */
        float hysteresis{0.05f};
    };

    /**
     * @brief The level of detail a cell @p distance metres from the viewer
     *        is drawn at, or @ref foliage_culled, by @p lods, from the
     *        level @p previous it was drawn at last (@ref foliage_culled for
     *        none), which the hysteresis keeps it at near a distance.
     */
    ALPHA_API uint8_t select_foliage_level(float distance,
                                           const foliage_lod_distances& lods,
                                           uint8_t previous) noexcept;

    /** @brief One cell of a @ref foliage_cell_grid: the plants of one type standing in one square of the grid. */
    struct foliage_cell
    {
        /** @brief The cell's square: its column and row, counted from the layer's origin along X and Y. */
        int32_t column{0};
        int32_t row{0};

        /** @brief The type of its plants. */
        uint32_t type{0};

        /** @brief Its plants, @c order()[first] onwards, @ref count of them. */
        uint32_t first{0};
        uint32_t count{0};

        /** @brief A box around every one of its plants' meshes, in the layer's space. */
        core::math::aabb bounds{};
    };

    /** @brief A foliage layer's plants, bucketed into the cells of a square grid by type (see the file comment). */
    class ALPHA_API foliage_cell_grid
    {
    public:
        /**
         * @brief Buckets @p instances into cells @p cell_size metres
         *        across, aligned to the layer's origin, one per square and
         *        type that has a plant, ordered by type, then row, then
         *        column; a plant keeps its order among its cell's.
         *
         * @p type_bounds holds each type's box in its own space, which
         *        each plant's turned and scaled about its position; a plant
         *        of a type past them is left out. A cell size not above 0
         *        makes no cells.
         */
        void build(std::span<const assets::foliage_instance> instances,
                   std::span<const core::math::aabb> type_bounds,
                   float cell_size);

        /** @brief Forgets every cell. */
        void clear() noexcept;

        /** @brief The side of a cell, in metres; 0 before the first @ref build. */
        float cell_size() const noexcept
        {
            return m_cell_size;
        }

        /** @brief The cells, ordered by type, row and column. */
        std::span<const foliage_cell> cells() const noexcept
        {
            return m_cells;
        }

        /** @brief The plants @ref build was given, as indices into them, cell after cell. */
        std::span<const uint32_t> order() const noexcept
        {
            return m_order;
        }

    private:
        float m_cell_size{0.0f};
        std::vector<foliage_cell> m_cells;
        std::vector<uint32_t> m_order;
    };

    /** @brief What @ref select_foliage_cells picked. */
    struct foliage_selection
    {
        /** @brief The cells drawn, and those past their type's draw distance. */
        uint32_t cells_drawn{0};
        uint32_t cells_culled{0};

        /** @brief The plants of the cells drawn and of those culled. */
        uint64_t instances_drawn{0};
        uint64_t instances_culled{0};

        /** @brief The plants of the cells drawn at each level of detail. */
        std::array<uint64_t, foliage_max_levels> instances_per_level{};
    };

    /**
     * @brief Picks the level of detail of each of @p cells from @p viewer,
     *        in the layer's space, by its type's distances in @p types
     *        (@ref select_foliage_level, at the distance from the viewer to
     *        the nearest point of the cell's bounds), into @p levels, which
     *        holds each cell's level from the last pick (@ref foliage_culled
     *        for a new one) and is as long as @p cells. A cell of a type
     *        past @p types is culled.
     */
    ALPHA_API foliage_selection select_foliage_cells(std::span<const foliage_cell> cells,
                                                     std::span<const foliage_lod_distances> types,
                                                     const core::math::vec3& viewer,
                                                     std::span<uint8_t> levels);
} // namespace rendering_engine
