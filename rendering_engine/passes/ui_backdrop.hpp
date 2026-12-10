// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file ui_backdrop.hpp
 * @brief How the UI pass blurs what lies behind a panel: the Gaussian's
 *        taps at half the composition's resolution and the regions each
 *        step draws.
 *
 * Device-free and unit-tested; @c shaders/passes/ui_backdrop_blur.hlsl
 * weighs its taps as @ref ui_backdrop_weight does. A panel styled
 * @c backdrop-filter: blur(<r>) hands its proxy a @ref ui_backdrop; at the
 * panel's first draw the UI pass ends its render pass over the composition
 * target, blurs the region its blur reaches into a target at half its
 * resolution along one axis and then the other, and opens a render pass
 * over the composition again to draw the blurred image into the panel's
 * rounded rect (@c shaders/passes/ui_backdrop.hlsl), under the scissor
 * @ref backdrop_draw_scissor gives, before the panel's own quads.
 */

#pragma once

#include <cstdint>

#include <core/export.hpp>
#include <rendering_engine/ui_clip.hpp>

namespace rendering_engine
{
    /** @brief The most taps either side of a texel the blur reads. */
    inline constexpr int ui_backdrop_max_taps = 48;

    /** @brief The blur of a backdrop at half the composition's resolution: its deviation and its taps either side, in
     * texels. */
    struct ui_backdrop_blur_plan
    {
        float sigma{0.5f};
        int taps{1};
    };

    /**
     * @brief The half-resolution blur that blurs by @p blur pixels of the
     *        composition: half the deviation, at least half a texel, and
     *        taps out to three deviations, at most @ref ui_backdrop_max_taps.
     */
    ALPHA_API ui_backdrop_blur_plan plan_ui_backdrop_blur(float blur);

    /** @brief The weight of the tap @p step texels from the centre in a Gaussian of @p sigma texels, the centre's 1. */
    ALPHA_API float ui_backdrop_weight(int step, float sigma);

    /**
     * @brief The scissor the blurred backdrop of @p backdrop draws under on
     *        a @p width x @p height target: its rect's pixels inside
     *        @p clip (the panel's own scissor).
     */
    ALPHA_API ui_scissor backdrop_draw_scissor(const ui_backdrop& backdrop,
                                               const ui_scissor& clip,
                                               uint32_t width,
                                               uint32_t height);

    /**
     * @brief The scissor each blur step draws under on its target of
     *        @p width x @p height texels, half the composition's
     *        @p composition_width x @p composition_height: the backdrop's
     *        draw scissor @p drawn, halved, grown by the blur's taps so the
     *        second step reads what the first wrote.
     */
    ALPHA_API ui_scissor backdrop_blur_scissor(const ui_scissor& drawn,
                                               const ui_backdrop_blur_plan& plan,
                                               uint32_t composition_width,
                                               uint32_t composition_height,
                                               uint32_t width,
                                               uint32_t height);

    /** @brief The pixels both @p a and @p b cover; empty when they do not meet. */
    ALPHA_API ui_scissor intersect_scissors(const ui_scissor& a, const ui_scissor& b);
} // namespace rendering_engine
