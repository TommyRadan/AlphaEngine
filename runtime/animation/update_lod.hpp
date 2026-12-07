// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file update_lod.hpp
 * @brief How often an animator is updated, by its distance from the views
 *        and whether any of them sees it: the animation update level of
 *        detail.
 *
 * With update LOD on, an animator within @ref update_lod_settings::distance
 * of the nearest view, or with no view to measure from, advances every fixed
 * step as it does without it; one further away advances every second step
 * up to twice that distance, every fourth up to four times, and so on, at
 * most every @ref update_lod_settings::max_interval steps; and one that no
 * view's frustum holds advances every @ref update_lod_settings::offscreen_interval
 * steps, wherever it stands. A step it skips costs nothing: its IK, its
 * clips or graph and its root motion wait, and the next step it advances on
 * covers the time the skipped steps let pass, so it stays in time, crosses
 * every clip event on the way (fired once, on that step) and its root motion
 * covers the same ground. Between two of its updates it holds its pose,
 * rather than blending between them, so its skin palette is not computed
 * again until it next advances. The animators of a crowd at one distance are
 * spread over the steps of their interval, so the cost of each step is even.
 * See @c runtime::advance_animators.
 */

#pragma once

#include <core/export.hpp>

namespace runtime::animation
{
    /**
     * @brief The animation update LOD settings: the engine's @c animation
     *        section (settings.json, the environment, the command line).
     */
    struct update_lod_settings
    {
        /**
         * @brief Whether animators are updated less often with distance and while unseen; off by default, so every
         *        animator advances every fixed step. An animator can override it
         *        (@c runtime::animator_component::set_update_lod). Set from @c animation.update_lod in
         *        settings.json, @c ALPHAENGINE_ANIMATION_UPDATE_LOD or @c --animation-update-lod.
         */
        bool enabled{false};

        /**
         * @brief How far from the nearest view, in metres, an animator still advances every step; at each doubling
         *        of it the interval doubles. Set from @c animation.lod_distance, @c ALPHAENGINE_ANIMATION_LOD_DISTANCE
         *        or @c --animation-lod-distance.
         */
        float distance{10.0f};

        /**
         * @brief The most fixed steps between two updates of an animator a view sees. Set from
         *        @c animation.lod_max_interval, @c ALPHAENGINE_ANIMATION_LOD_MAX_INTERVAL or
         *        @c --animation-lod-max-interval.
         */
        unsigned int max_interval{8};

        /**
         * @brief The fixed steps between two updates of an animator no view sees. Set from
         *        @c animation.lod_offscreen_interval, @c ALPHAENGINE_ANIMATION_LOD_OFFSCREEN_INTERVAL or
         *        @c --animation-lod-offscreen-interval.
         */
        unsigned int offscreen_interval{8};
    };

    /** @brief The most fixed steps between two updates the settings accept. */
    inline constexpr unsigned int max_update_interval = 64;

    /**
     * @brief Every how many fixed steps an animator @p distance metres from
     *        the nearest view advances under @p settings (see the file notes):
     *        1 with update LOD off or within @ref update_lod_settings::distance,
     *        @ref update_lod_settings::offscreen_interval when no view sees it
     *        (@p visible false), else 2 to the power of one more than the
     *        whole doublings of the distance past it, at most
     *        @ref update_lod_settings::max_interval. Never below 1 or above
     *        @ref max_update_interval.
     */
    ALPHA_API unsigned int update_interval(const update_lod_settings& settings, float distance, bool visible) noexcept;
} // namespace runtime::animation
