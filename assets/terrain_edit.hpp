// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file terrain_edit.hpp
 * @brief Editing a terrain's maps (assets/terrain.hpp): brushes that sculpt
 *        its heightmap and paint its splat map, and the heights a collider
 *        is built from, with the splat map's holes cut out of it.
 *
 * Device-free: @c runtime::terrain_component applies a brush to the maps it
 * keeps and brings its tiles and its collider up to what the brush changed;
 * the unit tests check the brushes and the collision heights alone.
 */

#pragma once

#include <cstdint>
#include <span>

#include <assets/image.hpp>
#include <assets/terrain.hpp>
#include <core/export.hpp>
#include <core/math/vec2.hpp>

namespace assets
{
    /**
     * @brief The splat map texel that weighs the four layers alike, as a
     *        terrain with no splat map draws them: every texel of the splat
     *        map a terrain makes to paint on when it has none.
     */
    inline constexpr color terrain_even_weights{64, 64, 64, 64};

    /** @brief What a @ref terrain_brush does where it is applied. */
    enum class terrain_brush_mode : uint8_t
    {
        /** Raises the heights by up to @ref terrain_brush::strength metres. */
        raise,
        /** Lowers the heights by up to @ref terrain_brush::strength metres. */
        lower,
        /** Blends each height towards the mean of its neighbours by up to @ref terrain_brush::strength. */
        smooth,
        /** Blends the heights towards the height at the brush's centre by up to @ref terrain_brush::strength. */
        flatten,
        /**
         * Blends each splat map texel towards @ref terrain_brush::layer alone
         * by up to @ref terrain_brush::strength, which fills a hole.
         */
        paint,
        /** Cuts a hole: sets the four weights of each texel where the brush weighs at least a half to 0. */
        hole,
    };

    /**
     * @brief A brush that edits a terrain's maps around a point: what it
     *        does, how far it reaches and how strongly.
     *
     * Its weight (@ref terrain_brush_weight) is 1 out to
     * (1 - @ref falloff) of its @ref radius and fades smoothly to 0 at the
     * radius, and scales its @ref strength at each sample or texel.
     */
    struct terrain_brush
    {
        terrain_brush_mode mode{terrain_brush_mode::raise};

        /** @brief How far the brush reaches from its centre, in metres. */
        float radius{8.0f};

        /**
         * @brief How strongly one application edits: metres at the centre
         *        for @c raise and @c lower, a blend in [0, 1] for @c smooth,
         *        @c flatten and @c paint; @c hole ignores it.
         */
        float strength{0.5f};

        /** @brief The part of the radius, in [0, 1], over which the weight fades to 0 at its edge. */
        float falloff{0.5f};

        /** @brief The layer @c paint paints, 0 to 3. */
        uint32_t layer{0};
    };

    /** @brief A rectangle of a terrain map's samples or texels: columns [min_x, max_x), rows [min_y, max_y). */
    struct terrain_rect
    {
        uint32_t min_x{0};
        uint32_t min_y{0};
        uint32_t max_x{0};
        uint32_t max_y{0};

        /** @brief Whether the rectangle holds nothing. */
        constexpr bool empty() const noexcept
        {
            return max_x <= min_x || max_y <= min_y;
        }

        /** @brief Grows the rectangle to hold @p other as well; an empty one changes nothing. */
        constexpr void merge(const terrain_rect& other) noexcept
        {
            if (other.empty())
            {
                return;
            }
            if (empty())
            {
                *this = other;
                return;
            }
            min_x = other.min_x < min_x ? other.min_x : min_x;
            min_y = other.min_y < min_y ? other.min_y : min_y;
            max_x = other.max_x > max_x ? other.max_x : max_x;
            max_y = other.max_y > max_y ? other.max_y : max_y;
        }

        friend constexpr bool operator==(const terrain_rect&, const terrain_rect&) = default;
    };

    /** @brief What one application of a brush changed. */
    struct terrain_edit
    {
        /** @brief The heightmap samples changed. */
        terrain_rect samples;

        /** @brief The splat map texels changed. */
        terrain_rect texels;

        /** @brief Whether the brush changed anything. */
        constexpr bool changed() const noexcept
        {
            return !samples.empty() || !texels.empty();
        }
    };

    /** @brief The weight of @p brush at @p distance metres from its centre, in [0, 1]. */
    ALPHA_API float terrain_brush_weight(const terrain_brush& brush, float distance) noexcept;

    /**
     * @brief Applies @p brush once at @p centre, in the terrain's space, to
     *        the maps of a terrain @p size metres across and
     *        @p height_scale metres high (as @ref terrain_heightfield
     *        places them): its heightmap @p heights for the sculpting
     *        modes, its splat map @p splat for @c paint and @c hole.
     *
     * @c flatten levels towards @p centre_height, in metres above the
     * terrain's bottom; heights stay between the bottom and the top. A map
     * the mode edits that is empty, or a brush of no radius, changes
     * nothing.
     *
     * @return the samples and texels changed.
     */
    ALPHA_API terrain_edit apply_terrain_brush(heightmap& heights,
                                               image& splat,
                                               float size,
                                               float height_scale,
                                               const core::math::vec2& centre,
                                               float centre_height,
                                               const terrain_brush& brush);

    /**
     * @brief Whether the heightmap sample (@p column, @p row) of a heightmap
     *        @p resolution samples across is cut from a collider by the
     *        holes of @p splat: whether every cell around it is a hole.
     *
     * A cell is a hole when the splat map's texel at its centre is
     * (@ref is_terrain_hole). A collider leaves out every triangle with a
     * corner cut, so it leaves out the cells of a hole at least two cells
     * across, but for half a cell at two of its corners, and no cell that
     * is not a hole; a hole narrower than that is drawn but stays solid.
     * An empty splat map cuts nothing.
     */
    ALPHA_API bool
    is_terrain_sample_hole(const image& splat, uint32_t resolution, uint32_t column, uint32_t row) noexcept;

    /**
     * @brief The heights of @p field's samples in @p samples, in metres
     *        above the terrain's bottom, row by row into @p out (at least
     *        the rectangle's width times its height): @p no_collision for a
     *        sample @p splat cuts (@ref is_terrain_sample_hole) or past the
     *        heightmap's last column or row.
     */
    ALPHA_API void terrain_collision_heights(const terrain_heightfield& field,
                                             const image& splat,
                                             const terrain_rect& samples,
                                             float no_collision,
                                             std::span<float> out);

    /**
     * @brief The heightmap samples whose collision heights the splat map
     *        texels @p texels can change (@ref is_terrain_sample_hole), for
     *        a heightmap @p resolution samples across and a splat map
     *        @p splat_width × @p splat_height texels.
     */
    ALPHA_API terrain_rect terrain_samples_of_texels(const terrain_rect& texels,
                                                     uint32_t resolution,
                                                     uint32_t splat_width,
                                                     uint32_t splat_height) noexcept;
} // namespace assets
