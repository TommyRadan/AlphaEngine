// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/gpu/display.hpp>

namespace rendering_engine::gpu
{
    const char* display_encoding_name(display_encoding encoding) noexcept
    {
        switch (encoding)
        {
        case display_encoding::sdr:
            return "sdr";
        case display_encoding::hdr10:
            return "hdr10";
        case display_encoding::scrgb:
            return "scrgb";
        }
        return "sdr";
    }

    display_encoding resolve_display_encoding(display_encoding requested,
                                              const display_capabilities& capabilities) noexcept
    {
        switch (requested)
        {
        case display_encoding::hdr10:
            return capabilities.hdr10 ? display_encoding::hdr10 : display_encoding::sdr;
        case display_encoding::scrgb:
            return capabilities.scrgb ? display_encoding::scrgb : display_encoding::sdr;
        case display_encoding::sdr:
            break;
        }
        return display_encoding::sdr;
    }

    display_capabilities merge_display_state(const display_capabilities& capabilities,
                                             const display_hdr_state& state) noexcept
    {
        display_capabilities merged = capabilities;
        merged.hdr_enabled = capabilities.hdr_enabled || state.enabled;
        if (!(merged.sdr_white_nits > 0.0f) && state.sdr_white_nits > 0.0f)
        {
            merged.sdr_white_nits = state.sdr_white_nits;
        }
        if (!(merged.peak_nits > 0.0f) && state.headroom > 0.0f && merged.sdr_white_nits > 0.0f)
        {
            merged.peak_nits = state.headroom * merged.sdr_white_nits;
        }
        return merged;
    }
} // namespace rendering_engine::gpu
