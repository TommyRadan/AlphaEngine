// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file crowd_lane_component.hpp
 * @brief A lane crowd agents follow, as a spline through points about its node.
 */

#pragma once

#include <vector>

#include <core/math/vec3.hpp>

namespace runtime
{
    /**
     * @brief Makes a lane of the engine's crowds
     *        (runtime/crowd/lane_network.hpp): a spline through @ref points,
     *        in the node's local space, one way from the first to the last,
     *        @ref width wide, with a speed limit. A lane leads into every
     *        lane whose first point lies near its last, a junction, through
     *        which its agents go on.
     *
     * It is a lane while its node is effectively active in an enabled scene;
     * moving its node or changing it changes the lane at the crowd's next
     * update (@c crowd_world::sync_lanes). Plain data, registered as
     * @c "crowd_lane".
     */
    struct crowd_lane_component
    {
        /** @brief The spline's points in the node's local space, first to last; at least two make a lane. */
        std::vector<core::math::vec3> points{core::math::vec3{0.0f, 0.0f, 0.0f}, core::math::vec3{10.0f, 0.0f, 0.0f}};
        /** @brief How wide it is, in metres: its agents spread across it. */
        float width{2.0f};
        /** @brief The fastest its agents move, in metres a second; 0 for their archetypes' own. */
        float speed_limit{0.0f};
    };
} // namespace runtime
