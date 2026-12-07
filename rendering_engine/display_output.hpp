// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file display_output.hpp
 * @brief How the frame reaches the display in HDR output: the encoding the
 *        renderer asks the device for, the paper white, and the CPU twin of
 *        the display output pass's encode (shaders/passes/display_output.hlsl).
 *
 * Device-free, so the unit tests hold the encode to its reference values.
 * In HDR output (@ref graphics_settings::hdr_output) the post chain, the UI
 * and the tool overlays draw into a composition target as they draw into
 * the SDR swapchain: gamma-2.2-encoded colour, 1 being SDR white. The
 * display output pass decodes it, scales it so SDR white is the paper
 * white, and encodes it for the swapchain: PQ over Rec. 2020 for HDR10,
 * linear Rec. 709 with 1 at 80 nits for scRGB, and for a swapchain that
 * fell back to SDR the composition as the SDR swapchain stores it, a colour
 * over SDR white scaled down by its brightest channel to keep its hue.
 */

#pragma once

#include <core/export.hpp>
#include <core/math/vec3.hpp>
#include <rendering_engine/gpu/display.hpp>
#include <rendering_engine/graphics_settings.hpp>
#include <rendering_engine/post_settings.hpp>

namespace rendering_engine
{
    /** @brief The format of the composition target HDR output draws into. */
    inline constexpr gpu::texture_format composition_format = gpu::texture_format::rgba16_float;

    /** @brief The paper white, in nits, where neither the setting nor the display names one. */
    inline constexpr float default_paper_white_nits = 200.0f;

    /** @brief The peak, in nits, where neither the setting nor the display names one. */
    inline constexpr float default_hdr_peak_nits = 1000.0f;

    /**
     * @brief Where the HDR tonemap leaves the SDR curve: its output keeps the
     *        SDR curve's while the brightest channel stays at or below this,
     *        in linear display-referred units with 1 at SDR white.
     */
    inline constexpr float hdr_tonemap_knee = 0.6f;

    /** @brief The luminance of scRGB's 1.0, in nits. */
    inline constexpr float scrgb_unit_nits = 80.0f;

    /** @brief The luminance of PQ's 1.0, in nits: the top of the SMPTE ST 2084 range. */
    inline constexpr float pq_peak_nits = 10000.0f;

    /**
     * @brief The encoding the renderer asks the device for in @p mode on a
     *        display offering @p capabilities: SDR when off; for
     *        @ref hdr_output_mode::automatic, HDR10, else scRGB, while the
     *        display's HDR mode is on, and SDR otherwise; the named encoding
     *        for the others (the device falls back to SDR where the display
     *        lacks it).
     */
    ALPHA_API gpu::display_encoding requested_display_encoding(hdr_output_mode mode,
                                                               const gpu::display_capabilities& capabilities) noexcept;

    /**
     * @brief The paper white, in nits: @p setting where it is set (above 0),
     *        else the display's SDR white level where it reports one, else
     *        @ref default_paper_white_nits.
     */
    ALPHA_API float resolve_paper_white(float setting, const gpu::display_capabilities& capabilities) noexcept;

    /**
     * @brief The peak, in nits: @p setting where it is set (above 0), else the
     *        display's peak luminance where it reports one, else
     *        @ref default_hdr_peak_nits.
     */
    ALPHA_API float resolve_hdr_peak(float setting, const gpu::display_capabilities& capabilities) noexcept;

    /**
     * @brief The headroom HDR output tonemaps into: how far over SDR white the
     *        brightest highlight goes, @p peak_nits over @p paper_white_nits,
     *        and at least 1 (a peak at or below the paper white leaves the SDR
     *        curve as it is).
     */
    ALPHA_API float hdr_headroom(float peak_nits, float paper_white_nits) noexcept;

    /**
     * @brief The CPU twin of the tonemap pass's curve (shaders/passes/
     *        tonemap.hlsl) without colour grading: the exposed scene colour
     *        @p exposed through @p op, in linear display-referred units with
     *        1 at SDR white, extended for HDR output with @p headroom.
     *
     * The SDR curve's output in [0, 1] is kept while its brightest channel
     * stays at or below @ref hdr_tonemap_knee; above it the colour is scaled,
     * keeping its hue, so the brightest channel rises along a smooth shoulder
     * (the square of how far past the knee it is) from the knee to
     * @p headroom, which it reaches where the SDR curve reaches SDR white. A
     * headroom of 1 is the SDR curve itself.
     */
    ALPHA_API core::math::vec3
    hdr_tonemap(const core::math::vec3& exposed, tonemap_operator op, float headroom) noexcept;

    /** @brief The SMPTE ST 2084 (PQ) signal, in [0, 1], of @p nits (clamped to [0, @ref pq_peak_nits]). */
    ALPHA_API float pq_encode(float nits) noexcept;

    /** @brief The luminance, in nits, of the PQ signal @p signal: the inverse of @ref pq_encode. */
    ALPHA_API float pq_decode(float signal) noexcept;

    /** @brief @p linear, linear Rec. 709 / sRGB primaries, in Rec. 2020's (ITU-R BT.2087). */
    ALPHA_API core::math::vec3 rec709_to_rec2020(const core::math::vec3& linear) noexcept;

    /**
     * @brief What the display output pass writes for the composition value
     *        @p composed (gamma-2.2-encoded, 1 being SDR white) in
     *        @p encoding at a paper white of @p paper_white_nits, into a
     *        swapchain that gamma-encodes its stores itself when
     *        @p swapchain_encodes_srgb (an sRGB swapchain in SDR).
     */
    ALPHA_API core::math::vec3 encode_for_display(const core::math::vec3& composed,
                                                  gpu::display_encoding encoding,
                                                  float paper_white_nits,
                                                  bool swapchain_encodes_srgb) noexcept;
} // namespace rendering_engine
