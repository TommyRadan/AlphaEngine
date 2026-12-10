// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file world_object_component.hpp
 * @brief Where an object of a world edited as one streams: the grid its
 *        cell is on, or the persistent level, and the data layers it
 *        belongs to (assets/world_partition.hpp).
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
        /**
         * @brief The data layers it belongs to, by name, separated by
         *        commas; empty for none. It streams in its cell's part of
         *        that set of layers, in while every one of them is.
         */
        std::string data_layers;
    };
} // namespace runtime
