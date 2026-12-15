// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file ui_world_pointer.hpp
 * @brief The pointer in the world: the camera's ray through a point of the
 *        screen, and where it meets a world panel's quad
 *        (runtime/components/ui_panel_component.hpp), in the pixels its
 *        document is laid out in. Device-free.
 */

#pragma once

#include <optional>

#include <core/export.hpp>
#include <core/math/dmat4.hpp>
#include <core/math/dvec3.hpp>
#include <core/math/mat4.hpp>
#include <core/math/ray.hpp>
#include <core/math/vec2.hpp>
#include <runtime/node_handle.hpp>

namespace rendering_engine
{
    struct render_world;
}

namespace runtime
{
    struct node;
    struct scene_manager;

    /** @brief What the world's UI pointer follows. */
    enum class ui_world_pointer_mode
    {
        /** @brief The camera's ray through the pointer: a mouse, a finger. */
        pointer,
        /** @brief The camera's ray through the screen's centre, a crosshair's. */
        crosshair,
        /** @brief None: world panels take no pointer. */
        off,
    };

    /**
     * @brief The ray of a camera of @p view and @p projection (in render
     *        space, the world shifted by @p render_origin) through @p point,
     *        in pixels of a drawable @p drawable large from its top-left,
     *        in world space: from the camera's plane through the point,
     *        unit length. None for an empty drawable or a projection that
     *        cannot be inverted.
     */
    ALPHA_API std::optional<core::math::dray> camera_ray(const core::math::mat4& view,
                                                         const core::math::mat4& projection,
                                                         const core::math::dvec3& render_origin,
                                                         const core::math::vec2& point,
                                                         const core::math::vec2& drawable);

    /**
     * @brief The camera ray (@ref camera_ray) through @p point of the screen,
     *        @p drawable pixels large, of the camera whose view holds it: of
     *        @p world's enabled cameras that draw into a rectangle of the
     *        screen (a split screen's, an inset's), the highest priority one
     *        whose rectangle holds the point, the last created on a tie,
     *        through the point in its rectangle; else the active camera
     *        across the whole screen. None where no camera's view holds it.
     */
    ALPHA_API std::optional<core::math::dray> screen_ray(const rendering_engine::render_world& world,
                                                         const core::math::vec2& point,
                                                         const core::math::vec2& drawable);

    /** @brief Where a ray meets a world panel's quad. */
    struct ui_panel_hit
    {
        /** @brief The point on the quad, from its top-left (0, 0) to its bottom-right (1, 1) as its front shows it. */
        core::math::vec2 uv{0.0f, 0.0f};
        /** @brief The ray's parameter at the hit: its distance for a unit direction. */
        double distance{0.0};
        /** @brief Whether the ray meets the quad's front, the side its node's +X faces. */
        bool front{true};
    };

    /**
     * @brief Where @p ray meets the quad of a world panel whose node's world
     *        matrix is @p node_world and whose quad is @p world_size metres
     *        (@c ui_panel_component::world_size): standing in the node's Y-Z
     *        plane, centred on it, facing +X, its width along +Y and its top
     *        towards +Z.
     *
     * None when the ray runs along the plane or meets it behind its origin,
     * from behind a one-sided quad (@p two_sided false), or, while
     * @p bounded, outside the quad; unbounded, the point on the quad's plane
     * is given wherever it lies, as a press held on a panel follows the
     * pointer off it.
     */
    ALPHA_API std::optional<ui_panel_hit> hit_panel_quad(const core::math::dray& ray,
                                                         const core::math::dmat4& node_world,
                                                         const core::math::vec2& world_size,
                                                         bool two_sided,
                                                         bool bounded = true);

    /** @brief A world panel the pointer is on, and where in its document's pixels. */
    struct ui_world_target
    {
        /** @brief The node the panel's widgets are built under, whose documents take the pointer. */
        node_handle root;
        /** @brief The point in the document's pixels, from its top-left. */
        core::math::vec2 point{0.0f, 0.0f};
        /** @brief The pixels the document is laid out in: the panel's texture. */
        core::math::vec2 drawable{0.0f, 0.0f};
        /** @brief The ray's parameter at the hit. */
        double distance{0.0};
    };

    /**
     * @brief The nearest world panel @p ray meets among the effectively
     *        active nodes of every enabled scene of @p scenes whose panel has
     *        widgets, and where on its document (@ref hit_panel_quad).
     */
    ALPHA_API std::optional<ui_world_target> pick_world_panel(scene_manager& scenes, const core::math::dray& ray);

    /**
     * @brief Where @p ray meets the plane of the world panel whose widgets
     *        are built under @p root, wherever on the plane, as a press held
     *        on it follows the pointer; none when @p root is no panel's or
     *        the ray misses the plane.
     */
    ALPHA_API std::optional<ui_world_target> project_onto_panel(const node_handle& root, const core::math::dray& ray);
} // namespace runtime
