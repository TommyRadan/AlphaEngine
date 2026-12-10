// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file gradient.hpp
 * @brief Sampling a stylesheet's gradients: the colour at a place along
 *        one, where a point of a box falls along it, the ramp a panel
 *        uploads, and what a ui vertex carries for the shader.
 *
 * Device-free; the CPU twin of the gradient in @c shaders/materials/ui.hlsl.
 * A panel's fill or border gradient is drawn per pixel: the panel uploads
 * the gradient as a ramp of @ref gradient_ramp_width texels
 * (@ref bake_gradient_ramp) and each of its quads carries
 * @ref gradient_vertex_parameters, from which the shader finds each pixel's
 * place along the gradient (@ref gradient_coordinate) and samples the ramp
 * there. A label's text gradient colours each glyph's corners
 * (@ref sample_gradient at their places), so it is exact for a linear
 * gradient of two stops and follows any other glyph by glyph.
 */

#pragma once

#include <cstddef>
#include <vector>

#include <assets/color.hpp>
#include <core/export.hpp>
#include <core/math/vec2.hpp>
#include <core/math/vec4.hpp>
#include <rendering_engine/ui/stylesheet.hpp>

namespace rendering_engine::ui
{
    /** @brief The texels of a gradient's ramp. */
    inline constexpr std::size_t gradient_ramp_width = 256;

    /**
     * @brief @p gradient's colour at @p t along it (clamped to 0 .. 1): the
     *        first stop's before it, the last's after it, and between two
     *        stops their colours mixed channel by channel; black for a
     *        gradient of no stops.
     */
    ALPHA_API assets::color sample_gradient(const style_gradient& gradient, float t);

    /**
     * @brief Where the point @p local (pixels from the box's centre, before
     *        its rotation) of a box @p half pixels from its centre to each
     *        side falls along @p gradient: 0 at its start, 1 at its end.
     *
     * A linear gradient's line runs through the centre at its angle, as
     * long as the box measures across it (CSS's gradient line); a radial
     * one's from its centre to the box's corner farthest from it, a circle
     * through that corner or an ellipse of the box's proportions through it.
     */
    ALPHA_API float
    gradient_coordinate(const style_gradient& gradient, const core::math::vec2& local, const core::math::vec2& half);

    /** @brief @p gradient sampled at @p width places from 0 to 1, as the ramp a panel uploads. */
    ALPHA_API std::vector<assets::color> bake_gradient_ramp(const style_gradient& gradient,
                                                            std::size_t width = gradient_ramp_width);

    /**
     * @brief What a ui vertex carries for @p gradient (@c ui_vertex::gradient):
     *        x the mode (1 a linear fill, 2 a radial fill, 3 a linear
     *        border, 4 a radial border; 0 none), and for a linear gradient
     *        its direction in y and z, for a radial one its centre in y and
     *        z and 1 in w for a circle.
     */
    ALPHA_API core::math::vec4 gradient_vertex_parameters(const style_gradient& gradient, bool border);
} // namespace rendering_engine::ui
