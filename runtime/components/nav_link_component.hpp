// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file nav_link_component.hpp
 * @brief A link of the navigation mesh between two points its walkable
 *        area does not join.
 */

#pragma once

#include <string>

#include <core/math/vec3.hpp>

namespace runtime
{
    /**
     * @brief Links its node's position to @ref end on the navigation mesh
     *        (runtime/navigation/navigation_world.hpp): a jump down, a gap, a
     *        ladder; Detour's off-mesh connection.
     *
     * An agent whose path takes the link moves straight along it. The link
     * is of the area @ref area names (runtime/navigation/navigation_settings.hpp),
     * whose cost and flags a path weighs and filters it by. The link
     * is part of the mesh of the scene it is in while its node is
     * effectively active; moving or changing it builds the tiles it touches
     * again. Plain data, registered as @c "nav_link".
     */
    struct nav_link_component
    {
        /** @brief Where the link ends, in the node's local space. */
        core::math::vec3 end{1.0f, 0.0f, 0.0f};
        /** @brief How far from either end an agent may be to take it. */
        float radius{0.5f};
        /** @brief Whether it is taken from its end back to its start too. */
        bool bidirectional{true};
        /** @brief The area it is of, as @c navigation.areas names it; empty for the default. */
        std::string area;
    };
} // namespace runtime
