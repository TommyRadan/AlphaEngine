// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cmath>
#include <initializer_list>

#include <rendering_engine/display_output.hpp>

namespace
{
    namespace gpu = rendering_engine::gpu;
    namespace math = core::math;
    using rendering_engine::hdr_output_mode;
} // namespace

TEST_CASE("display output: PQ matches SMPTE ST 2084's reference values and inverts")
{
    // The signal of 0, 100, 203 (the BT.2408 reference white), 1000 and
    // 10000 nits.
    CHECK(rendering_engine::pq_encode(0.0f) == doctest::Approx(0.0f).epsilon(1e-5));
    CHECK(rendering_engine::pq_encode(100.0f) == doctest::Approx(0.508078f).epsilon(1e-4));
    CHECK(rendering_engine::pq_encode(203.0f) == doctest::Approx(0.580690f).epsilon(1e-4));
    CHECK(rendering_engine::pq_encode(1000.0f) == doctest::Approx(0.751827f).epsilon(1e-4));
    CHECK(rendering_engine::pq_encode(10000.0f) == doctest::Approx(1.0f));
    // Past the range it clamps.
    CHECK(rendering_engine::pq_encode(20000.0f) == doctest::Approx(1.0f));
    CHECK(rendering_engine::pq_encode(-5.0f) == doctest::Approx(0.0f).epsilon(1e-5));
    for (const float nits : {0.5f, 10.0f, 80.0f, 203.0f, 600.0f, 4000.0f, 10000.0f})
    {
        CHECK(rendering_engine::pq_decode(rendering_engine::pq_encode(nits)) == doctest::Approx(nits).epsilon(1e-3));
    }
}

TEST_CASE("display output: Rec. 709 primaries in Rec. 2020 keep white and grey")
{
    const math::vec3 white = rendering_engine::rec709_to_rec2020(math::vec3{1.0f, 1.0f, 1.0f});
    CHECK(white.x == doctest::Approx(1.0f).epsilon(1e-4));
    CHECK(white.y == doctest::Approx(1.0f).epsilon(1e-4));
    CHECK(white.z == doctest::Approx(1.0f).epsilon(1e-4));
    // A saturated Rec. 709 red sits inside Rec. 2020: mostly red, some green.
    const math::vec3 red = rendering_engine::rec709_to_rec2020(math::vec3{1.0f, 0.0f, 0.0f});
    CHECK(red.x == doctest::Approx(0.627404f));
    CHECK(red.y == doctest::Approx(0.069097f));
    CHECK(red.z == doctest::Approx(0.016392f));
}

TEST_CASE("display output: each encoding puts SDR white at the paper white")
{
    const math::vec3 white{1.0f, 1.0f, 1.0f};

    SUBCASE("SDR keeps the composition, clamped to SDR white, as the SDR swapchain stores it")
    {
        const math::vec3 bright{1.5f, 0.5f, -0.25f};
        const math::vec3 out = rendering_engine::encode_for_display(bright, gpu::display_encoding::sdr, 200.0f, false);
        CHECK(out.x == doctest::Approx(1.0f));
        CHECK(out.y == doctest::Approx(0.5f));
        CHECK(out.z == doctest::Approx(0.0f));
        // An sRGB swapchain encodes on store, so the pass writes linear.
        const math::vec3 linear =
            rendering_engine::encode_for_display(bright, gpu::display_encoding::sdr, 200.0f, true);
        CHECK(linear.y == doctest::Approx(std::pow(0.5f, 2.2f)));
    }

    SUBCASE("scRGB is linear, 1.0 being 80 nits")
    {
        const math::vec3 at_80 =
            rendering_engine::encode_for_display(white, gpu::display_encoding::scrgb, 80.0f, false);
        CHECK(at_80.x == doctest::Approx(1.0f));
        const math::vec3 at_200 =
            rendering_engine::encode_for_display(white, gpu::display_encoding::scrgb, 200.0f, false);
        CHECK(at_200.y == doctest::Approx(2.5f));
        const math::vec3 grey = rendering_engine::encode_for_display(
            math::vec3{0.5f, 0.5f, 0.5f}, gpu::display_encoding::scrgb, 200.0f, false);
        CHECK(grey.z == doctest::Approx(std::pow(0.5f, 2.2f) * 2.5f));
        // Above SDR white the composition goes past the paper white.
        const math::vec3 above = rendering_engine::encode_for_display(
            math::vec3{2.0f, 2.0f, 2.0f}, gpu::display_encoding::scrgb, 80.0f, false);
        CHECK(above.x == doctest::Approx(std::pow(2.0f, 2.2f)));
    }

    SUBCASE("HDR10 is PQ of the paper white's nits")
    {
        const math::vec3 out = rendering_engine::encode_for_display(white, gpu::display_encoding::hdr10, 203.0f, false);
        CHECK(out.x == doctest::Approx(0.580690f).epsilon(1e-3));
        CHECK(out.y == doctest::Approx(0.580690f).epsilon(1e-3));
        CHECK(out.z == doctest::Approx(0.580690f).epsilon(1e-3));
        CHECK(rendering_engine::pq_decode(out.y) == doctest::Approx(203.0f).epsilon(2e-3));
        const math::vec3 black = rendering_engine::encode_for_display(
            math::vec3{0.0f, 0.0f, 0.0f}, gpu::display_encoding::hdr10, 203.0f, false);
        CHECK(black.x == doctest::Approx(0.0f).epsilon(1e-5));
        const math::vec3 above = rendering_engine::encode_for_display(
            math::vec3{1.5f, 1.5f, 1.5f}, gpu::display_encoding::hdr10, 203.0f, false);
        CHECK(rendering_engine::pq_decode(above.x) == doctest::Approx(203.0f * std::pow(1.5f, 2.2f)).epsilon(5e-3));
    }
}

TEST_CASE("display output: the requested encoding follows the mode and the display")
{
    gpu::display_capabilities sdr_display;
    sdr_display.hdr10 = true;
    sdr_display.scrgb = true;
    gpu::display_capabilities hdr_display = sdr_display;
    hdr_display.hdr_enabled = true;
    gpu::display_capabilities scrgb_only;
    scrgb_only.hdr_enabled = true;
    scrgb_only.scrgb = true;

    CHECK(rendering_engine::requested_display_encoding(hdr_output_mode::off, hdr_display) ==
          gpu::display_encoding::sdr);
    CHECK(rendering_engine::requested_display_encoding(hdr_output_mode::automatic, hdr_display) ==
          gpu::display_encoding::hdr10);
    CHECK(rendering_engine::requested_display_encoding(hdr_output_mode::automatic, scrgb_only) ==
          gpu::display_encoding::scrgb);
    // Auto stays in SDR while the system's HDR mode is off, whatever the
    // swapchain could carry.
    CHECK(rendering_engine::requested_display_encoding(hdr_output_mode::automatic, sdr_display) ==
          gpu::display_encoding::sdr);
    // A named encoding is asked for as named; the device falls back.
    CHECK(rendering_engine::requested_display_encoding(hdr_output_mode::hdr10, gpu::display_capabilities{}) ==
          gpu::display_encoding::hdr10);
    CHECK(rendering_engine::requested_display_encoding(hdr_output_mode::scrgb, gpu::display_capabilities{}) ==
          gpu::display_encoding::scrgb);
}

TEST_CASE("display output: the paper white is the setting, else the display's SDR white, else 200 nits")
{
    gpu::display_capabilities reported;
    reported.sdr_white_nits = 240.0f;
    CHECK(rendering_engine::resolve_paper_white(300.0f, reported) == doctest::Approx(300.0f));
    CHECK(rendering_engine::resolve_paper_white(0.0f, reported) == doctest::Approx(240.0f));
    CHECK(rendering_engine::resolve_paper_white(0.0f, gpu::display_capabilities{}) ==
          doctest::Approx(rendering_engine::default_paper_white_nits));
}
