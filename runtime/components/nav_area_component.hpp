// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file nav_area_component.hpp
 * @brief Marks the navigation mesh's ground inside a box as an area.
 */

#pragma once

#include <string>

#include <core/math/vec3.hpp>

namespace runtime
{
    /**
     * @brief Makes the walkable ground of the navigation mesh
     *        (runtime/navigation/navigation_world.hpp) inside a box at its
     *        node of the area @ref area names: a road, a swamp, a door's
     *        threshold. The area's cost and flags are the @c navigation
     *        settings section's (runtime/navigation/navigation_settings.hpp);
     *        an area no entry names leaves the ground as it is, with a
     *        warning.
     *
     * The box, @ref center and @ref half_extents in the node's local space,
     * is turned and scaled with its node, and marks the ground whose height
     * lies between its lowest and highest corner under the outline it casts
     * on the ground. It is part of the mesh of the scene it is in while its
     * node is effectively active; moving or changing it builds the tiles it
     * touches again. Where two boxes overlap, the one met later in the scene
     * wins. Plain data, registered as @c "nav_area".
     */
    struct nav_area_component
    {
        /** @brief The area's name, as @c navigation.areas names it; empty or @c default for the default ground. */
        std::string area;
        /** @brief The box's centre in the node's local space. */
        core::math::vec3 center{};
        /** @brief Half the box's size along each local axis. */
        core::math::vec3 half_extents{1.0f, 1.0f, 1.0f};
    };
} // namespace runtime
