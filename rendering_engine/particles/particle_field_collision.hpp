// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file particle_field_collision.hpp
 * @brief How a particle bounces off the global distance field: the CPU
 *        twin of @c shaders/passes/particle_field_collision.hlsl.
 *
 * After the simulation has moved the frame's particles, the field collision
 * (@ref particle_system::record_field_collision) takes every live particle
 * of an emitter that collides with the distance field
 * (@c assets::particle_collision_mode::distance_field), reads the field's
 * distance at its centre in the world and, where that is less than its
 * radius, pushes it out along the field's gradient to the radius and
 * bounces its velocity as the depth collision does: it keeps @c bounce of
 * the velocity into the surface, reversed, and loses @c friction of the
 * velocity along it. A particle deeper inside than one step's travel (one
 * spawned inside a thick wall, say) is left alone, as the depth collision
 * leaves one passing behind an object, and a point no level of the field
 * holds is open.
 */

#pragma once

#include <algorithm>

#include <core/math/vec3.hpp>

namespace rendering_engine
{
    /** @brief A particle's centre and velocity in the world. */
    struct particle_motion
    {
        core::math::vec3 position{0.0f, 0.0f, 0.0f};
        core::math::vec3 velocity{0.0f, 0.0f, 0.0f};
    };

    /**
     * @brief How deep inside the surface a particle may be and still be
     *        pushed out: two steps' travel at @p speed over @p step
     *        seconds, at least the field's cell @p cell, plus its
     *        @p radius.
     */
    inline float particle_field_reach(float speed, float step, float cell, float radius) noexcept
    {
        return std::max(speed * step * 2.0f, cell) + radius;
    }

    /**
     * @brief @p motion after touching the field, whose distance at its
     *        centre is @p distance and whose gradient there is the unit
     *        @p normal: pushed out to @p radius and bounced by @p bounce
     *        and @p friction where @p distance is under @p radius and above
     *        minus @p reach (@ref particle_field_reach), unchanged
     *        otherwise. A particle already leaving the surface keeps its
     *        velocity.
     */
    inline particle_motion particle_field_response(particle_motion motion,
                                                   float radius,
                                                   float distance,
                                                   const core::math::vec3& normal,
                                                   float reach,
                                                   float bounce,
                                                   float friction) noexcept
    {
        if (distance >= radius || distance <= -reach)
        {
            return motion;
        }
        motion.position = motion.position + normal * (radius - distance);
        const float into = core::math::dot(motion.velocity, normal);
        if (into < 0.0f)
        {
            const core::math::vec3 along = motion.velocity - normal * into;
            motion.velocity = along * (1.0f - friction) - normal * (into * bounce);
        }
        return motion;
    }
} // namespace rendering_engine
