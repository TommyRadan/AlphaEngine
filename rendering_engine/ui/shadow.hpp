// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file shadow.hpp
 * @brief The shadows of a stylesheet's @c box-shadow and @c text-shadow:
 *        where a box's shadow lies, how it is blurred, and what a ui vertex
 *        carries for the shader.
 *
 * Device-free; the CPU twin of the shadows in @c shaders/materials/ui.hlsl.
 * A panel draws each of its box shadows as one quad with no pass of its own:
 * the quad carries the panel's own rounded rect as its shape (the box an
 * outer shadow is cut away under, or the padding box an inset one is cut
 * to) and @ref shadow_vertex_parameters, and the shader blurs the shadow's
 * rounded rect (@ref shadow_box) analytically (@ref rounded_box_shadow):
 * the Gaussian integrated in closed form across the box, by the error
 * function, and sampled at a few points along it. A label draws its text
 * shadows and its outline as copies of its glyphs, widened and softened
 * through the distance field (@ref text_effect_parameters).
 */

#pragma once

#include <core/export.hpp>
#include <core/math/vec2.hpp>
#include <core/math/vec4.hpp>
#include <rendering_engine/ui/stylesheet.hpp>

namespace rendering_engine::ui
{
    /** @brief A ui vertex's gradient mode for a quad that draws a box shadow outside its shape. */
    inline constexpr float shadow_mode_outer = 5.0f;
    /** @brief A ui vertex's gradient mode for a quad that draws a box shadow inside its shape. */
    inline constexpr float shadow_mode_inset = 6.0f;
    /** @brief A ui vertex's gradient mode for a glyph quad of a text shadow or outline. */
    inline constexpr float text_effect_mode = 7.0f;
    /** @brief The least standard deviation a shadow is blurred by, in pixels: a hard shadow's smoothed edge. */
    inline constexpr float min_shadow_sigma = 0.5f;
    /** @brief The steps along a box's height @ref rounded_box_shadow samples. */
    inline constexpr int shadow_samples = 8;

    /** @brief The standard deviation a CSS blur radius of @p blur pixels blurs by: half of it. */
    ALPHA_API float shadow_sigma(float blur);

    /** @brief A rounded rect in a box's frame: its centre's offset from the box's, its half extent and its radius. */
    struct shadow_rect
    {
        core::math::vec2 center{0.0f, 0.0f};
        core::math::vec2 half_size{0.0f, 0.0f};
        float radius{0.0f};
    };

    /**
     * @brief The rounded rect @p shadow is cast by, for a box of half
     *        extent @p half_size and corner radius @p radius (for an inset
     *        shadow, the padding box): moved by its offset and grown by its
     *        spread (an inset shadow's hole shrunk by it), its radius with
     *        it, a square corner staying square.
     */
    ALPHA_API shadow_rect shadow_box(const style_shadow& shadow, core::math::vec2 half_size, float radius);

    /**
     * @brief How far a quad drawing @p shadow outside its box reaches past
     *        the box on each side, in pixels: its offset, its spread and
     *        three standard deviations of its blur.
     */
    ALPHA_API float shadow_reach(const style_shadow& shadow);

    /**
     * @brief The coverage, 0 to 1, of a rounded rect of half extent
     *        @p half_size and corner radius @p radius centred on the origin,
     *        blurred by a Gaussian of standard deviation @p sigma, at
     *        @p point: the shader's evaluation, exactly integrated across
     *        the box and sampled @ref shadow_samples times along it, with
     *        the error function approximated as the shader does.
     */
    ALPHA_API float rounded_box_shadow(core::math::vec2 point, core::math::vec2 half_size, float radius, float sigma);

    /**
     * @brief What a ui vertex carries for a box shadow: its mode (outer or
     *        inset), the standard deviation of its blur and its offset; the
     *        vertex's shape is the box and its radius, and its border width
     *        the spread.
     */
    ALPHA_API core::math::vec4 shadow_vertex_parameters(const style_shadow& shadow);

    /**
     * @brief What a glyph quad of a text shadow or outline carries: the
     *        mode, how much of the field's range one texel of the glyph
     *        cache spans (the font's spread), how far the outline moves out
     *        and the blur's width, in pixels.
     */
    ALPHA_API core::math::vec4 text_effect_parameters(float font_spread, float outline, float blur);
} // namespace rendering_engine::ui
