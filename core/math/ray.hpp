// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#pragma once

#include <core/export.hpp>
#include <core/math/dvec3.hpp>
#include <core/math/vec3.hpp>

namespace core::math
{
    /**
     * @brief Half-line starting at @ref origin and running along
     *        @ref direction.
     *
     * The direction need not be unit length: @ref point_at scales it as
     * given, so a parameter reads as a distance only when the direction is
     * normalised. Queries that report a hit distance (the physics raycast)
     * normalise it themselves.
     */
    struct ALPHA_API ray
    {
        vec3 origin{0.0f, 0.0f, 0.0f};
        vec3 direction{1.0f, 0.0f, 0.0f};

        constexpr ray() noexcept = default;
        constexpr ray(const vec3& in_origin, const vec3& in_direction) noexcept
            : origin{in_origin}, direction{in_direction}
        {
        }

        /** @brief The point @c origin + @p t * @c direction. */
        vec3 point_at(float t) const noexcept;
    };

    /**
     * @brief A @ref ray whose origin is a world position in doubles
     *        (core/math/dvec3.hpp): a query far from the world's origin
     *        starts where it is asked to. The direction stays a float.
     */
    struct dray
    {
        dvec3 origin{0.0, 0.0, 0.0};
        vec3 direction{1.0f, 0.0f, 0.0f};

        constexpr dray() noexcept = default;
        constexpr dray(const dvec3& in_origin, const vec3& in_direction) noexcept
            : origin{in_origin}, direction{in_direction}
        {
        }

        /** @brief Widens a float ray; exact, and implicit, so a query takes either. */
        constexpr dray(const ray& source) noexcept : origin{source.origin}, direction{source.direction} {}

        /** @brief The point @c origin + @p t * @c direction, in doubles. */
        dvec3 point_at(double t) const noexcept
        {
            return origin + dvec3{direction} * t;
        }
    };
} // namespace core::math
