// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file mesh_lod.hpp
 * @brief Which level of detail a mesh draws with: the coarsest whose
 *        simplification error stays under a pixel threshold on screen,
 *        with hysteresis so a mesh at the threshold does not flicker
 *        between levels.
 *
 * Device-free, so it is unit-tested; the mesh draw builder picks each
 * proxy's level with it every frame, for the active camera.
 */

#pragma once

#include <cstdint>
#include <span>

#include <assets/mesh_data.hpp>
#include <core/export.hpp>
#include <core/math/aabb.hpp>
#include <core/math/mat4.hpp>
#include <core/math/vec3.hpp>

namespace rendering_engine
{
    struct camera_proxy;

    /** @brief The view levels of detail are picked for. */
    struct lod_view
    {
        /** @brief Whether levels are picked at all; without, every mesh draws its full level. */
        bool enabled{false};
        /** @brief The camera's position in world space. */
        core::math::vec3 eye{};
        /**
         * @brief Screen pixels one world unit covers at distance 1 (a
         *        perspective camera) or at any distance (an orthographic one).
         */
        float pixels_per_unit{0.0f};
        bool perspective{true};
        /** @brief The most error, in pixels, a level may show. */
        float error_pixels{1.0f};
        /**
         * @brief A mesh moves to a coarser level only once that level's
         *        error is this fraction under @ref error_pixels, so one at
         *        the threshold keeps its level.
         */
        float hysteresis{0.25f};
    };

    /**
     * @brief The view of @p camera rendering to a viewport @p viewport_height
     *        pixels high, picking levels whose error stays under
     *        @p error_pixels; disabled when @p error_pixels is 0 or there is
     *        no camera.
     */
    ALPHA_API lod_view make_lod_view(const camera_proxy* camera, float viewport_height, float error_pixels);

    /**
     * @brief The level of @p lods a mesh at @p bounds (world space), placed by
     *        @p world, draws with in @p view, given the level @p current it
     *        drew with last frame: the coarsest level whose error, scaled by
     *        the placement and projected at the distance of the nearest point
     *        of the box's bounding sphere, is at most
     *        @ref lod_view::error_pixels — when that is coarser than
     *        @p current, the coarsest that is also under the hysteresis
     *        margin, or @p current when none is. Level 0 for a mesh with no
     *        levels, a disabled view or a camera inside the sphere.
     */
    ALPHA_API uint32_t select_lod(std::span<const assets::mesh_lod> lods,
                                  const core::math::aabb& bounds,
                                  const core::math::mat4& world,
                                  const lod_view& view,
                                  uint32_t current);
} // namespace rendering_engine
