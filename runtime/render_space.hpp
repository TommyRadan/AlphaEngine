// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file render_space.hpp
 * @brief A node's pose as the render extraction writes it: relative to the
 *        render world's origin (rendering_engine/render_origin.hpp).
 */

#pragma once

#include <core/math/aabb.hpp>
#include <core/math/dmat4.hpp>
#include <core/math/mat4.hpp>
#include <rendering_engine/render_world.hpp>
#include <runtime/node.hpp>
#include <runtime/render_pose_stamp.hpp>

namespace runtime
{
    /** @brief The stamp @p owner's pose in @p world has now. */
    inline render_pose_stamp render_pose_stamp_of(const node& owner, const rendering_engine::render_world& world)
    {
        return render_pose_stamp{owner.world_version(), world.origin_revision()};
    }

    /** @brief @p world_matrix in @p world's render space. */
    inline core::math::mat4 to_render_space(const core::math::dmat4& world_matrix,
                                            const rendering_engine::render_world& world)
    {
        return core::math::relative_to(world_matrix, world.render_origin());
    }

    /**
     * @brief @p description in @p world's render space: the world-space box
     *        of a description its proxy does not place (an instanced draw's,
     *        @ref rendering_engine::mesh_description::placed) moved by the
     *        render origin; any other as it is.
     */
    inline rendering_engine::mesh_description in_render_space(rendering_engine::mesh_description description,
                                                              const rendering_engine::render_world& world)
    {
        if (!description.placed && description.bounds.has_value() && world.render_origin() != core::math::dvec3{})
        {
            description.bounds = core::math::transform(*description.bounds,
                                                       core::math::translate(-core::math::vec3{world.render_origin()}));
        }
        return description;
    }

    /** @brief @p owner's world matrix in @p world's render space. */
    inline core::math::mat4 render_matrix(const node& owner, const rendering_engine::render_world& world)
    {
        return to_render_space(owner.world_matrix(), world);
    }
} // namespace runtime
