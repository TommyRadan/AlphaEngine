// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file streaming_source_component.hpp
 * @brief Marks a node, a player or a camera say, as a place a streamed world
 *        loads its cells around (runtime/world_streaming.hpp).
 */

#pragma once

namespace runtime
{
    /**
     * @brief A place the world streamer loads cells around: every cell whose
     *        box comes within @ref radius of the node's world position is
     *        loaded, and stays loaded until the node is the world's unload
     *        margin further away.
     */
    struct streaming_source_component
    {
        /** @brief How far around the node cells load, in metres. */
        float radius{64.0f};
    };
} // namespace runtime
