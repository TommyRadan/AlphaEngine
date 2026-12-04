// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file decal_selection.hpp
 * @brief The decals one view draws, chosen once per frame, and the fades
 *        that thin them out.
 *
 * Device-free, so it is unit-tested.
 */

#pragma once

#include <cstdint>
#include <span>
#include <vector>

#include <core/export.hpp>
#include <core/math/frustum.hpp>
#include <core/math/vec3.hpp>
#include <rendering_engine/decals/decal.hpp>

namespace rendering_engine
{
    /** @brief Upper bound of @c graphics_settings::decal_budget. */
    inline constexpr uint32_t max_decal_budget = 4096;

    /**
     * @brief The most decals one light cluster lists; a cluster that more
     *        decals reach keeps the first this many in blend order.
     */
    inline constexpr uint32_t max_decals_per_cluster = 128;

    /** @brief The bits of @ref frame_decal::maps: which of its maps a decal's atlas layer holds. */
    inline constexpr uint32_t decal_map_albedo = 1u << 0;
    inline constexpr uint32_t decal_map_normal = 1u << 1;
    inline constexpr uint32_t decal_map_surface = 1u << 2;

    /**
     * @brief A decal the frame can draw: its proxy, the layers of the decal
     *        atlas its maps were resampled into, and where it stands among
     *        the world's decals.
     */
    struct frame_decal
    {
        const decal_proxy* proxy{nullptr};

        // The layer of the decal atlas its albedo map was resampled into
        // (its normal and surface maps take the two after it), and which
        // maps it has (@ref decal_map_albedo, ...); the rest read as
        // constants.
        uint32_t layer{0};
        uint32_t maps{0};

        // Its position among the world's decals (creation order), which
        // orders decals of equal sort order.
        uint32_t order{0};
    };

    /** @brief A decal a view draws, and how far its distance fade leaves it. */
    struct selected_decal
    {
        const frame_decal* decal{nullptr};

        // The distance fade (@ref decal_distance_fade) from the view's eye,
        // in (0, 1].
        float fade{1.0f};
    };

    /**
     * @brief The decals one view draws, chosen by @ref select_view_decals,
     *        in the order they blend in.
     */
    struct view_decals
    {
        // In ascending @ref decal_settings::sort_order, then
        // @ref frame_decal::order: the order the lit materials blend them
        // in, and the order the decal clusters list them in.
        std::vector<selected_decal> decals;

        // Decals outside the view's frustum or faded out by distance.
        uint32_t culled{0};

        // Decals in view past the budget, the farthest from the eye first.
        uint32_t dropped{0};
    };

    /**
     * @brief The distance fade of a decal at @p distance from the eye,
     *        between @ref decal_settings::fade_distance_start and
     *        @ref decal_settings::fade_distance_end: 1 up to @p start,
     *        falling linearly to 0 at @p end (a step at @p end when @p start
     *        is not below it), and 1 everywhere when @p end is not positive.
     */
    ALPHA_API float decal_distance_fade(float distance, float start, float end) noexcept;

    /**
     * @brief The cosines the lit materials compare a surface's facing with
     *        (@ref decal_angle_fade): x of @p start_degrees, y of
     *        @p end_degrees, each angle clamped to [0, 180].
     */
    struct decal_angle_cosines
    {
        float start{0.5f};
        float end{0.0f};
    };

    /** @brief The cosines of @p start_degrees and @p end_degrees (see @ref decal_angle_cosines). */
    ALPHA_API decal_angle_cosines make_decal_angle_cosines(float start_degrees, float end_degrees) noexcept;

    /**
     * @brief The angle fade of a surface whose normal makes the cosine
     *        @p facing with the direction back toward the decal: 1 at
     *        @p cosines.start and above, falling linearly to 0 at
     *        @p cosines.end (a step at @p cosines.end when the two meet).
     *        The C++ twin of @c decal_angle_fade in
     *        @c shaders/include/decals.hlsli.
     */
    ALPHA_API float decal_angle_fade(float facing, const decal_angle_cosines& cosines) noexcept;

    /**
     * @brief Selects the decals a view draws.
     *
     * Keeps every decal of @p decals whose box meets @p frustum (all of them
     * without one) and whose distance fade from @p eye leaves something;
     * when more than @p budget remain, keeps the @p budget nearest the eye.
     * The kept ones are ordered by ascending sort order, then by
     * @ref frame_decal::order.
     *
     * @param decals The frame's decals.
     * @param frustum The view's frustum, or @c nullptr to cull nothing.
     * @param eye The view's eye, which the distance fade and the budget
     *        measure from.
     * @param budget The most decals kept.
     * @param out Replaced with the view's decals.
     */
    ALPHA_API void select_view_decals(std::span<const frame_decal> decals,
                                      const core::math::frustum* frustum,
                                      const core::math::vec3& eye,
                                      uint32_t budget,
                                      view_decals& out);
} // namespace rendering_engine
