// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file display_bands.hpp
 * @brief The bands of distance a crowd's agents are drawn in: a mesh near,
 *        a lighter mesh farther, a card farther still, nothing beyond.
 */

#pragma once

#include <cstdint>

namespace runtime::crowd
{
    /** @brief How an agent is drawn, nearest first. */
    enum class display_band : std::uint8_t
    {
        near = 0,
        mid = 1,
        impostor = 2,
        hidden = 3,
    };

    /** @brief The distances from the camera, in metres, at which the bands begin. */
    struct display_bands
    {
        /** @brief Beyond this an agent draws its mid mesh. */
        float mid_distance{25.0f};
        /** @brief Beyond this an agent draws as a card. */
        float impostor_distance{80.0f};
        /** @brief Beyond this an agent is not drawn. */
        float max_distance{400.0f};
        /**
         * @brief How much farther than a band's distance an agent must be to
         *        go to it, against flicker; a negative margin counts as 0.
         */
        float margin{2.0f};
    };

    /**
     * @brief The band an agent @p distance from the camera is drawn in, as it
     *        was drawn in @p previous: a farther band only past its distance
     *        and the margin, a nearer one as soon as within its distance.
     */
    inline display_band select_display_band(double distance, const display_bands& bands, display_band previous)
    {
        // A negative margin would put the edge going out nearer than the edge coming back, and the band would
        // flip every frame between them.
        const double margin = bands.margin > 0.0f ? bands.margin : 0.0;
        const auto band_at = [&bands, distance](double offset)
        {
            if (distance >= bands.max_distance + offset)
            {
                return display_band::hidden;
            }
            if (distance >= bands.impostor_distance + offset)
            {
                return display_band::impostor;
            }
            return distance >= bands.mid_distance + offset ? display_band::mid : display_band::near;
        };
        const display_band farther = band_at(margin);
        if (farther > previous)
        {
            return farther;
        }
        const display_band nearer = band_at(0.0);
        return nearer < previous ? nearer : previous;
    }
} // namespace runtime::crowd
