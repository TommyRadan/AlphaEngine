// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file streaming_source_component.hpp
 * @brief Marks a node, a player or a camera say, as a place a streamed world
 *        loads its cells around (runtime/world_streaming.hpp).
 */

#pragma once

#include <cstdint>

namespace runtime
{
    /**
     * @brief A place the world streamer loads cells around: every cell whose
     *        box comes within @ref radius of the node's world position (or
     *        its grid's loading range) is loaded, and stays loaded until the
     *        node is the world's unload margin further away; within
     *        @ref activation_radius it is activated as well.
     */
    struct streaming_source_component
    {
        /** @brief How far around the node cells load, in metres. */
        float radius{64.0f};
        /**
         * @brief How far around the node the cells it loads are activated,
         *        in metres, at most @ref radius; the cells loaded beyond it
         *        wait disabled. Negative: every cell it loads is activated.
         *        A grid's own activation range goes before it.
         */
        float activation_radius{-1.0f};
        /**
         * @brief Its cells' rank at a grid's cell limit: the cells within
         *        reach of a source of higher priority load first and may
         *        take the place of cells only sources of lower priority
         *        reach (see @c runtime::world_streamer).
         */
        std::int32_t priority{0};
    };
} // namespace runtime
