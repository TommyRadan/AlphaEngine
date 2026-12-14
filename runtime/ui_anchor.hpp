// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file ui_anchor.hpp
 * @brief Where a UI document anchored to a point of the world stands on the
 *        screen: the point projected through a camera, scaled by its
 *        distance, hidden behind the camera or held at the screen's edge.
 *        Device-free.
 */

#pragma once

#include <core/export.hpp>
#include <core/math/mat4.hpp>
#include <core/math/vec2.hpp>
#include <core/math/vec3.hpp>
#include <rendering_engine/ui/widget_transform.hpp>

namespace runtime
{
    /** @brief How an anchored document follows its point. */
    struct ui_anchor_settings
    {
        /** @brief The distance in metres at which it draws at its own size; 0 keeps that size at every distance. */
        float reference_distance{0.0f};
        /** @brief The least scale the distance takes it to. */
        float min_scale{0.25f};
        /** @brief The greatest scale the distance takes it to. */
        float max_scale{1.0f};
        /** @brief The distance in metres beyond which it hides; 0 for none. */
        float max_distance{0.0f};
        /** @brief Whether a point behind the camera or off the screen is shown at the screen's edge, towards it. */
        bool clamp_to_edge{false};
        /** @brief How far in from the screen's edges, in pixels, a point held there stands. */
        float edge_margin{32.0f};
    };

    /** @brief Where an anchored document stands this frame. */
    struct ui_anchor_projection
    {
        /** @brief Whether it shows: in front of the camera (or held at the edge) and within its distance. */
        bool visible{false};
        /** @brief Its point on the screen, in drawable pixels from the top-left, +y down. */
        core::math::vec2 point{0.0f, 0.0f};
        /** @brief The scale its distance gives it. */
        float scale{1.0f};
        /** @brief Its point's distance from the camera's eye, in metres. */
        float distance{0.0f};
        /** @brief Whether it was held at the screen's edge. */
        bool clamped{false};
    };

    /**
     * @brief Projects @p point through a camera of @p view_projection whose eye
     *        is @p eye (both in the same space) onto a drawable @p drawable
     *        pixels large, by @p settings.
     *
     * A point in front of the camera lands where it is drawn, the engine's y-up
     * clip space turned to pixel rows growing down. With @c clamp_to_edge a
     * point off the screen, or behind the camera, is moved onto the edge of the
     * screen inset by @c edge_margin, on the line from the screen's centre
     * towards where it lies (behind the camera, the side it would turn to); a
     * point behind the camera hides otherwise.
     */
    ALPHA_API ui_anchor_projection project_ui_anchor(const core::math::mat4& view_projection,
                                                     const core::math::vec3& eye,
                                                     const core::math::vec3& point,
                                                     const core::math::vec2& drawable,
                                                     const ui_anchor_settings& settings);

    /**
     * @brief The map that takes a document laid out in a box @p box pixels
     *        large to the screen: scaled by @p scale about the box's
     *        @p pivot (fractions of the box, from its top-left), which goes to
     *        @p point.
     */
    ALPHA_API rendering_engine::ui::affine_2d ui_anchor_map(const core::math::vec2& box,
                                                            const core::math::vec2& pivot,
                                                            const core::math::vec2& point,
                                                            float scale);
} // namespace runtime
