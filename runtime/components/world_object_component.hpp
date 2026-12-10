// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file world_object_component.hpp
 * @brief Where an object of a world edited as one streams: the grid its
 *        cell is on, or the persistent level (assets/world_partition.hpp).
 */

#pragma once

#include <string>

namespace runtime
{
    /**
     * @brief On the root of an object of a world's objects scene, the grid
     *        the partition puts it on, or that it is always loaded. It does
     *        nothing while the game runs; @c assets::partition_world reads
     *        it from the object's file.
     */
    struct world_object_component
    {
        /** @brief The grid it streams on, by name; empty for the world's first. */
        std::string grid;
        /** @brief Whether it goes to the persistent level, loaded with the world, rather than a cell. */
        bool always_loaded{false};
    };
} // namespace runtime
