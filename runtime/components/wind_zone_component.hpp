// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file wind_zone_component.hpp
 * @brief Component that changes the wind around its node.
 */

#pragma once

#include <cstdint>

#include <core/export.hpp>
#include <core/math/vec3.hpp>
#include <rendering_engine/wind/wind_field.hpp>

namespace runtime
{
    struct node;

    /** @brief The shape of a @ref wind_zone_component's volume, around its node. */
    enum class wind_zone_shape : std::uint8_t
    {
        box,    ///< @c half_extents along the node's axes
        sphere, ///< @c radius
    };

    /**
     * @brief Scales and turns the scene's wind in a box or a sphere around
     *        its node: the lee of a wall, a draughty pass, a street that
     *        leads the wind along it.
     *
     * The zone counts in full inside its volume and eases out over
     * @ref falloff metres beyond it. Zones that overlap all count: their
     * scales multiply and their turns add up. It does nothing in a scene
     * without a wind (@ref wind_component, @ref wind_system). On the CPU
     * every zone counts; a frame is drawn with the
     * @ref rendering_engine::wind_block_zones nearest to its camera.
     */
    struct ALPHA_API wind_zone_component
    {
        /** @brief The volume's shape. */
        wind_zone_shape shape{wind_zone_shape::box};

        /** @brief A box's half sides in metres, along the node's axes, before the node's scale. */
        core::math::vec3 half_extents{5.0f, 5.0f, 5.0f};

        /** @brief A sphere's radius in metres, before the node's scale, whose largest axis counts. */
        float radius{5.0f};

        /** @brief The distance beyond the volume over which the zone eases out, in metres of the world. */
        float falloff{2.0f};

        /** @brief What the wind's speed is multiplied by in the zone: 0 for calm, above 1 for a draught. */
        float scale{0.0f};

        /** @brief How far the wind is turned in the zone, in degrees from +X towards +Y. */
        float turn{0.0f};

        /** @brief The zone in the world, with @p owner's place, turn and scale. */
        rendering_engine::wind_zone in_world(const node& owner) const;
    };
} // namespace runtime
