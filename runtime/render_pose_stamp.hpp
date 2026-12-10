// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file render_pose_stamp.hpp
 * @brief What a render proxy's pose was written from
 *        (runtime/render_space.hpp).
 */

#pragma once

#include <cstdint>

namespace runtime
{
    /**
     * @brief What a proxy's pose was written from: the node's world-matrix
     *        stamp and the render origin's revision. A component writes the
     *        pose again when either moved.
     */
    struct render_pose_stamp
    {
        uint64_t world_version{0};
        uint64_t origin_revision{0};

        friend bool operator==(const render_pose_stamp&, const render_pose_stamp&) = default;
    };
} // namespace runtime
