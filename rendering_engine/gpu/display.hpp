// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file display.hpp
 * @brief How the swapchain's values reach the display: the encodings a
 *        device can present in (SDR, HDR10, scRGB), what the display
 *        offers, and the HDR10 metadata a device hands it.
 *
 * Device-free, so the renderer and the unit tests reason about the
 * display without a GPU: @ref resolve_display_encoding is the one rule
 * every backend follows to turn a requested encoding into the one it
 * builds its swapchain with.
 */

#pragma once

#include <cstdint>

#include <core/export.hpp>

namespace rendering_engine::gpu
{
    /**
     * @brief The encoding of the values a frame writes into the swapchain.
     *
     * The swapchain's format follows from it and stays the device's
     * choice, as for any pass that targets the backbuffer.
     */
    enum class display_encoding : uint8_t
    {
        /** @brief Display-referred colour in [0, 1], gamma-encoded for an SDR display (the default). */
        sdr,
        /** @brief HDR10: the SMPTE ST 2084 (PQ) curve over Rec. 2020 primaries, in a 10-bit format. */
        hdr10,
        /** @brief scRGB: linear Rec. 709 primaries in a 16-bit float format, 1.0 being 80 nits. */
        scrgb,
    };

    /**
     * @brief What the window system reports about the display a window is
     *        on (SDL's window HDR properties), handed to the device by the
     *        engine. A zero value is unknown.
     */
    struct display_hdr_state
    {
        /** @brief The display shows HDR content now (the system's HDR mode is on). */
        bool enabled{false};
        /** @brief The luminance of SDR white, in nits. */
        float sdr_white_nits{0.0f};
        /** @brief The brightest the display shows over SDR white, as a ratio (1 on an SDR display). */
        float headroom{0.0f};
    };

    /**
     * @brief What the display a device presents to offers, as far as the
     *        graphics API and the window system report it. A zero
     *        luminance is unknown.
     */
    struct display_capabilities
    {
        /** @brief The display shows HDR content now (the system's HDR mode is on). */
        bool hdr_enabled{false};
        /** @brief The device can present in @ref display_encoding::hdr10. */
        bool hdr10{false};
        /** @brief The device can present in @ref display_encoding::scrgb. */
        bool scrgb{false};
        /** @brief The luminance of SDR white, in nits. */
        float sdr_white_nits{0.0f};
        /** @brief The display's peak luminance, in nits. */
        float peak_nits{0.0f};
    };

    /**
     * @brief The HDR10 static metadata (SMPTE ST 2086 and CTA-861.3) a
     *        device hands the display while it presents in
     *        @ref display_encoding::hdr10: the mastering display's
     *        luminance range and the content's light levels, in nits. The
     *        primaries are Rec. 2020's and the white point D65.
     */
    struct hdr_metadata
    {
        /** @brief The mastering display's peak luminance. */
        float max_luminance{1000.0f};
        /** @brief The mastering display's black level. */
        float min_luminance{0.001f};
        /** @brief The brightest pixel of the content (MaxCLL). */
        float max_content_light_level{1000.0f};
        /** @brief The brightest frame average of the content (MaxFALL). */
        float max_frame_average_light_level{400.0f};
    };

    /** @brief The encoding's name, as settings and logs spell it ("sdr", "hdr10", "scrgb"). */
    ALPHA_API const char* display_encoding_name(display_encoding encoding) noexcept;

    /**
     * @brief The encoding a device builds its swapchain with when
     *        @p requested is asked for and the display offers
     *        @p capabilities: the requested one where the device can
     *        present in it, else @ref display_encoding::sdr, which every
     *        device can.
     */
    ALPHA_API display_encoding resolve_display_encoding(display_encoding requested,
                                                        const display_capabilities& capabilities) noexcept;

    /**
     * @brief @p capabilities as the graphics API reports them, completed
     *        from what the window system reports in @p state: HDR counts
     *        as enabled when either says so, the SDR white comes from the
     *        window system where the API gives none, and the peak from the
     *        window system's headroom over that white where the API gives
     *        none.
     */
    ALPHA_API display_capabilities merge_display_state(const display_capabilities& capabilities,
                                                       const display_hdr_state& state) noexcept;
} // namespace rendering_engine::gpu
