// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file buoyancy.hpp
 * @brief The forces water puts on a body floating in it: the lift of the
 *        water it displaces and the drag of moving through it, at points
 *        spread through a box that stands for the body.
 *
 * The box, of @c size around @c center in the body's own space, is cut into
 * two layers of four cells, each standing for an eighth of its volume at
 * its centre (@ref buoyancy_box_points). A cell lies under the water
 * surface over its centre by a share of its height (@ref buoyancy_submerged,
 * the height the cell spans in the world's Z), and its point is pushed
 * against gravity by the weight of the water that share of its volume
 * displaces, at the density of the water over it. Lying level on still
 * water, the cells' shares add up to the box's submerged volume exactly, so
 * a box of mass @c m and sides @c x and @c y comes to rest
 * @c m / (density @c x @c y) deep, its draft; tilted, its deeper side lifts
 * more, which turns a broad body back level; on waves, each cell follows
 * the surface over it. Each submerged point is also dragged against its own
 * velocity (the body's, and its spin about its centre of mass, at the
 * point), by the drag rate times its eighth of the mass times its share,
 * which settles the body's bobbing and spinning.
 *
 * Eight points place the lift more coarsely than the water does: a box half
 * again as broad as it is tall floats level at any density, as a real one
 * does, and a cube is turned back level under about a quarter or over three
 * quarters of the water's density, close to a real one's 0.21 and 0.79, but
 * one of a little more than an eighth to a quarter, or of three quarters to
 * seven eighths, can also come to rest tipped on an edge.
 *
 * Device-free and free of the physics engine: @c runtime::buoyancy_component
 * applies the forces to its node's rigidbody each fixed step.
 */

#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <vector>

#include <core/export.hpp>
#include <core/math/dmat4.hpp>
#include <core/math/dvec3.hpp>
#include <core/math/mat4.hpp>
#include <core/math/vec3.hpp>

namespace runtime::physics
{
    /// The cells a floating box is cut into.
    inline constexpr std::uint32_t buoyancy_point_count = 8;

    /** @brief One cell of a floating box: its centre in the body's own space and its volume. */
    struct buoyancy_point
    {
        core::math::vec3 position{0.0f, 0.0f, 0.0f};
        float volume{0.0f};
    };

    /**
     * @brief The cells of the box of @p size around @p center, in the body's
     *        own space: the centres of its halves along each axis, each with
     *        an eighth of its volume.
     */
    ALPHA_API std::array<buoyancy_point, buoyancy_point_count>
    buoyancy_box_points(const core::math::vec3& center, const core::math::vec3& size) noexcept;

    /**
     * @brief The share, 0 to 1, of a cell of @p height centred at the height
     *        @p z that lies under a surface at the height @p surface; with no
     *        height, 1 at or under the surface and 0 above it.
     */
    ALPHA_API float buoyancy_submerged(float z, float height, float surface) noexcept;

    /** @brief The body a floating box stands for, as the physics world last left it. */
    struct buoyancy_body
    {
        /** @brief Its world transform, which places the box, in doubles. */
        core::math::dmat4 world{1.0};
        /** @brief Its centre of mass in the world, which it spins about. */
        core::math::dvec3 center_of_mass{0.0, 0.0, 0.0};
        core::math::vec3 linear_velocity{0.0f, 0.0f, 0.0f};
        /** @brief Its spin in radians per second about the world's axes. */
        core::math::vec3 angular_velocity{0.0f, 0.0f, 0.0f};
        /** @brief Its mass in kilograms, which the drag scales with. */
        float mass{1.0f};
    };

    /** @brief The water over a point: its surface's height in the world and its density. */
    struct buoyancy_water
    {
        float height{0.0f};
        /** @brief In kilograms per cubic metre. */
        float density{1000.0f};
    };

    /** @brief A force on a floating body and the world point it acts at. */
    struct buoyancy_force
    {
        core::math::vec3 force{0.0f, 0.0f, 0.0f};
        core::math::dvec3 point{0.0, 0.0, 0.0};
    };

    /** @brief The water over the world point (x, y), or nothing where there is none. */
    using buoyancy_surface = std::function<std::optional<buoyancy_water>(double x, double y)>;

    /**
     * @brief Writes to @p forces the force on each cell of the box of
     *        @p size around @p center in @p body's own space that lies under
     *        the water @p surface finds over it: its lift against
     *        @p gravity, in metres per second squared, and its drag at
     *        @p drag per second. Returns the share, 0 to 1, of the box's
     *        volume under water.
     *
     * The box takes @p body's world transform, scale included; its cells'
     * heights are what each spans along the world's Z. @p forces is cleared
     * first and holds a force for each cell under water only.
     */
    ALPHA_API float buoyancy_forces(const buoyancy_body& body,
                                    const core::math::vec3& center,
                                    const core::math::vec3& size,
                                    float drag,
                                    const core::math::vec3& gravity,
                                    const buoyancy_surface& surface,
                                    std::vector<buoyancy_force>& forces);
} // namespace runtime::physics
