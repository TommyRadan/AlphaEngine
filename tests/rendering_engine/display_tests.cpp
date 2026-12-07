// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cstring>

#include <rendering_engine/gpu/display.hpp>

namespace
{
    namespace gpu = rendering_engine::gpu;
}

TEST_CASE("display: an encoding the device can present in is kept, any other falls back to SDR")
{
    gpu::display_capabilities none;
    CHECK(gpu::resolve_display_encoding(gpu::display_encoding::sdr, none) == gpu::display_encoding::sdr);
    CHECK(gpu::resolve_display_encoding(gpu::display_encoding::hdr10, none) == gpu::display_encoding::sdr);
    CHECK(gpu::resolve_display_encoding(gpu::display_encoding::scrgb, none) == gpu::display_encoding::sdr);

    gpu::display_capabilities scrgb_only;
    scrgb_only.scrgb = true;
    CHECK(gpu::resolve_display_encoding(gpu::display_encoding::scrgb, scrgb_only) == gpu::display_encoding::scrgb);
    // HDR10 does not fall back to scRGB: a display without HDR10 is taken
    // to be an SDR one.
    CHECK(gpu::resolve_display_encoding(gpu::display_encoding::hdr10, scrgb_only) == gpu::display_encoding::sdr);

    gpu::display_capabilities both;
    both.hdr10 = true;
    both.scrgb = true;
    CHECK(gpu::resolve_display_encoding(gpu::display_encoding::hdr10, both) == gpu::display_encoding::hdr10);
    CHECK(gpu::resolve_display_encoding(gpu::display_encoding::scrgb, both) == gpu::display_encoding::scrgb);
    CHECK(gpu::resolve_display_encoding(gpu::display_encoding::sdr, both) == gpu::display_encoding::sdr);
}

TEST_CASE("display: the window system's report completes what the graphics API reports")
{
    gpu::display_hdr_state state;
    state.enabled = true;
    state.sdr_white_nits = 240.0f;
    state.headroom = 4.0f;

    // Nothing from the API: everything comes from the window system.
    const gpu::display_capabilities from_state = gpu::merge_display_state({}, state);
    CHECK(from_state.hdr_enabled);
    CHECK_FALSE(from_state.hdr10);
    CHECK(from_state.sdr_white_nits == doctest::Approx(240.0f));
    CHECK(from_state.peak_nits == doctest::Approx(960.0f));

    // The API's own values win; the window system fills only the gaps.
    gpu::display_capabilities api;
    api.hdr10 = true;
    api.peak_nits = 1500.0f;
    const gpu::display_capabilities merged = gpu::merge_display_state(api, state);
    CHECK(merged.hdr10);
    CHECK(merged.hdr_enabled);
    CHECK(merged.sdr_white_nits == doctest::Approx(240.0f));
    CHECK(merged.peak_nits == doctest::Approx(1500.0f));

    // An unknown SDR white leaves the peak unknown too.
    gpu::display_hdr_state headroom_only;
    headroom_only.headroom = 2.0f;
    const gpu::display_capabilities unknown = gpu::merge_display_state({}, headroom_only);
    CHECK_FALSE(unknown.hdr_enabled);
    CHECK(unknown.peak_nits == 0.0f);
}

TEST_CASE("display: encodings are named as settings spell them")
{
    CHECK(std::strcmp(gpu::display_encoding_name(gpu::display_encoding::sdr), "sdr") == 0);
    CHECK(std::strcmp(gpu::display_encoding_name(gpu::display_encoding::hdr10), "hdr10") == 0);
    CHECK(std::strcmp(gpu::display_encoding_name(gpu::display_encoding::scrgb), "scrgb") == 0);
}
