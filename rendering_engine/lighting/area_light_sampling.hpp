// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file area_light_sampling.hpp
 * @brief Points on an area light's surface for the lightmap bake's shadow
 *        rays: the CPU twin of area_light_sample in
 *        shaders/passes/lightmap_bake.hlsl, device-free and unit-tested.
 *
 * Each shape is sampled uniformly by area, so a path's estimate of the light
 * a surface point receives is the light's radiance times the shape's area
 * times the receiver's and the emitter's cosines over the squared distance,
 * for an unoccluded sample on the side the light emits from.
 */

#pragma once

#include <core/export.hpp>
#include <core/math/vec3.hpp>

namespace rendering_engine
{
    /** @brief The shape of an area light as the bake packs it. */
    enum class area_light_shape
    {
        rect,
        disc,
        tube,
    };

    /**
     * @brief An area light's surface: a rect or a disc centred on @ref center
     *        with half-extent (rect) or radius (disc) axes @ref axis_x and
     *        @ref axis_y, emitting along cross(axis_x, axis_y) or from both
     *        faces; or a tube, the capsule along center +- @ref axis_x of
     *        @ref radius, emitting outward from all of its surface.
     */
    struct area_light_surface
    {
        area_light_shape shape{area_light_shape::rect};
        core::math::vec3 center{0.0f, 0.0f, 0.0f};
        core::math::vec3 axis_x{0.5f, 0.0f, 0.0f};
        core::math::vec3 axis_y{0.0f, 0.5f, 0.0f};
        float radius{0.05f};
        bool two_sided{false};
    };

    /** @brief One point of an area light's surface and the normal it emits along there. */
    struct area_light_point
    {
        core::math::vec3 position{0.0f, 0.0f, 0.0f};
        core::math::vec3 normal{0.0f, 0.0f, 1.0f};
    };

    /** @brief The area of @p surface: a rect's or a disc's face, a tube's whole capsule. */
    ALPHA_API float area_light_surface_area(const area_light_surface& surface) noexcept;

    /**
     * @brief The point of @p surface three uniform numbers in [0, 1) pick,
     *        uniformly by area: @p u and @p v place it on a rect or a disc, a
     *        tube's cylinder or one of its hemispherical caps, which @p w
     *        chooses between in proportion to their areas.
     */
    ALPHA_API area_light_point sample_area_light(const area_light_surface& surface, float u, float v, float w) noexcept;
} // namespace rendering_engine
