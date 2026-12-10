// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file distance_matching.hpp
 * @brief Distance matching: a clip played by how far its character has to
 *        go, or has gone, instead of by time, so a stop ends on its mark and
 *        a start lifts off as far as the character has moved.
 *
 * A clip's distance curve is how far its root has travelled over the ground
 * by each moment, the length of the path its root joint's translation track
 * draws across the plane square to the up axis. An animation graph builds
 * the curve of each clip a distance matching state plays, from the graph's
 * root motion joint, as the graph is set (@ref graph_instance); the state's
 * parameter then sets its playhead each step to where the clip has as far
 * left to travel as the parameter says (@ref distance_mode::stop) or has
 * travelled as far (@ref distance_mode::start), never back. A stop also
 * plays on by time, so it ends however the character moves, the distance
 * only pulling it ahead: when its own root motion moves the character, it
 * starts where the distance left puts it and lands on the mark. A start
 * follows the distance alone, so it plays as fast as gameplay moves the
 * character.
 */

#pragma once

#include <cstddef>
#include <vector>

#include <core/export.hpp>
#include <core/math/math.hpp>
#include <runtime/animation/animation_clip.hpp>

namespace runtime::animation
{
    /** @brief How far a clip's root has travelled over the ground by each moment of it. */
    struct ALPHA_API distance_curve
    {
        // Sample times, from 0 to the clip's duration, and the distance travelled by each.
        std::vector<float> times;
        std::vector<float> distances;

        /** @brief The distance the whole clip travels; 0 for an empty curve. */
        float total() const noexcept;

        /**
         * @brief The first time the clip has travelled @p distance by,
         *        between the samples around it; 0 at or below 0 and the end
         *        at or beyond the total.
         */
        float time_at(float distance) const noexcept;

        /** @brief The distance travelled by @p time, between the samples around it. */
        float distance_at(float time) const noexcept;
    };

    /**
     * @brief @p clip's distance curve: the path @p root_joint's translation
     *        track draws across the plane square to @p up, sampled
     *        @p sample_rate times a second. Empty when the clip has no
     *        translation for the joint.
     */
    ALPHA_API distance_curve build_distance_curve(const animation_clip& clip,
                                                  std::size_t root_joint,
                                                  const core::math::vec3& up,
                                                  float sample_rate = 120.0f);
} // namespace runtime::animation
