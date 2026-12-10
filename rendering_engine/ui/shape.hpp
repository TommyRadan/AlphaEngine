// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file shape.hpp
 * @brief The shapes a @c shape widget draws, tessellated into triangles on
 *        the CPU: rounded rects, ellipses, arcs (progress rings), lines and
 *        polygons, each with a fill and a stroke.
 *
 * Device-free and unit-tested. A shape (@ref style_shape, a style's
 * @c shape, @c shape-points, @c arc-start, @c arc-sweep, @c shape-value and
 * @c stroke-linecap) is laid out in the widget's box as a path
 * (@ref shape_path): a closed outline for a rect, an ellipse or a polygon,
 * whose stroke lies inside the box as a panel's border does (a polygon's is
 * centred on its points), and an open centre line for an arc, whose stroke
 * fits the box, and for a line. @ref tessellate_shape fills the closed path
 * (an arc's as the pie it sweeps) and strokes the path at its width, with
 * miter joins held to @ref miter_limit and the ends of an open path cut
 * square, rounded or squared off. With a @c fringe, every edge is drawn as a
 * band that fades from opaque to clear across that many pixels, centred on
 * the edge, so the shape is antialiased with no multisampling; with none the
 * triangles cover exactly the shape.
 */

#pragma once

#include <cstdint>
#include <optional>
#include <vector>

#include <assets/color.hpp>
#include <core/export.hpp>
#include <core/math/vec2.hpp>
#include <rendering_engine/ui/stylesheet.hpp>

namespace rendering_engine::ui
{
    /** @brief How long a miter join may grow, in half stroke widths, before it is cut short. */
    inline constexpr float miter_limit = 4.0f;

    /** @brief One vertex of a tessellated shape: a point of the widget's box, in pixels, and its colour. */
    struct shape_vertex
    {
        core::math::vec2 position{0.0f, 0.0f};
        assets::color color{255, 255, 255, 255};
    };

    /** @brief A tessellated shape: its vertices and the triangles over them, three indices each. */
    struct shape_mesh
    {
        std::vector<shape_vertex> vertices;
        std::vector<std::uint32_t> indices;
    };

    /** @brief What a shape is painted with: its fill, its stroke and the stroke's width, and a rect's corner radius. */
    struct shape_paint
    {
        std::optional<assets::color> fill;
        std::optional<assets::color> stroke;
        float stroke_width{0.0f};
        float corner_radius{0.0f};
    };

    /** @brief A path in the widget's box, in pixels: its points, and whether it closes back on its first. */
    struct shape_path
    {
        std::vector<core::math::vec2> points;
        bool closed{false};
    };

    /**
     * @brief The path @p shape takes in a box of @p size pixels, at
     *        @p inset pixels inside its outline (a closed rect's or
     *        ellipse's; an arc's centre line @p inset in from the box's
     *        edge): a rounded rect of @p corner_radius, an ellipse, the arc
     *        its start, sweep and value give (clockwise from up), or the
     *        line or polygon through its points (fractions of the box).
     */
    ALPHA_API shape_path shape_outline(const style_shape& shape,
                                       core::math::vec2 size,
                                       float corner_radius,
                                       float inset);

    /**
     * @brief How many segments an arc of @p radius pixels turning
     *        @p angle radians is cut into, so that no chord strays more
     *        than a quarter pixel from it.
     */
    ALPHA_API int arc_segments(float radius, float angle);

    /**
     * @brief Fills the closed path @p points with @p color into @p mesh,
     *        a band @p fringe pixels wide fading out across its edge.
     */
    ALPHA_API void
    fill_path(shape_mesh& mesh, const std::vector<core::math::vec2>& points, const assets::color& color, float fringe);

    /**
     * @brief Strokes @p path @p width pixels wide with @p color into
     *        @p mesh, its ends cut by @p cap where it is open, a band
     *        @p fringe pixels wide fading out across each edge.
     */
    ALPHA_API void stroke_path(shape_mesh& mesh,
                               const shape_path& path,
                               float width,
                               style_shape::line_cap cap,
                               const assets::color& color,
                               float fringe);

    /**
     * @brief @p shape in a box of @p size pixels painted with @p paint, as
     *        triangles: the fill under the stroke, each left out where its
     *        colour is clear or absent; @p fringe pixels of antialiasing.
     */
    ALPHA_API shape_mesh tessellate_shape(const style_shape& shape,
                                          core::math::vec2 size,
                                          const shape_paint& paint,
                                          float fringe = 1.0f);
} // namespace rendering_engine::ui
