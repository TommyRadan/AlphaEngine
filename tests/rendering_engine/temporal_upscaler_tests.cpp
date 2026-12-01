// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstdint>

#include <core/math/vec2.hpp>
#include <rendering_engine/passes/motion_vectors.hpp>
#include <rendering_engine/passes/post/temporal_upscaler.hpp>
#include <rendering_engine/passes/projection_jitter.hpp>

namespace
{
    namespace math = core::math;
    namespace re = rendering_engine;
} // namespace

TEST_CASE("temporal upscaler: the render extent is the output scaled, rounded, at least a texel")
{
    CHECK(re::scaled_extent(1920, 1.0f) == 1920);
    CHECK(re::scaled_extent(1920, 0.5f) == 960);
    CHECK(re::scaled_extent(1080, 0.5f) == 540);
    CHECK(re::scaled_extent(641, 0.5f) == 321);
    CHECK(re::scaled_extent(1280, 0.75f) == 960);
    CHECK(re::scaled_extent(3, 0.25f) == 1);
    CHECK(re::scaled_extent(0, 0.5f) == 1);
    // Never above the output, whatever the scale.
    CHECK(re::scaled_extent(100, 1.5f) == 100);
}

TEST_CASE("temporal upscaler: a sample counts most on the output pixel's centre and falls off within a pixel")
{
    CHECK(re::upsample_weight({0.0f, 0.0f}) == doctest::Approx(1.0f));
    const float half = re::upsample_weight({0.5f, 0.0f});
    const float one = re::upsample_weight({1.0f, 0.0f});
    CHECK(half < 1.0f);
    CHECK(one < half);
    CHECK(one == doctest::Approx(std::exp(-2.29f)));
    // Radially symmetric.
    CHECK(re::upsample_weight({0.3f, 0.4f}) == doctest::Approx(re::upsample_weight({0.5f, 0.0f})));
}

TEST_CASE("temporal upscaler: a jittered sample saw the point the jitter moved onto its texel's centre")
{
    constexpr uint32_t width = 320;
    constexpr uint32_t height = 180;

    // Without jitter, the texel's centre.
    const math::vec2 centre = re::jittered_sample_uv({10.0f, 20.0f}, width, height, {0.0f, 0.0f});
    CHECK(centre.x == doctest::Approx(10.5f / width));
    CHECK(centre.y == doctest::Approx(20.5f / height));

    // With it, the point whose jittered projection lands on that centre.
    const math::vec2 jitter = re::taa_jitter_ndc(7, width, height);
    const math::vec2 seen = re::jittered_sample_uv({10.0f, 20.0f}, width, height, jitter);
    const math::vec2 seen_ndc{seen.x * 2.0f - 1.0f, 1.0f - seen.y * 2.0f};
    const math::vec2 lands = re::ndc_to_uv({seen_ndc.x + jitter.x, seen_ndc.y + jitter.y});
    CHECK(lands.x == doctest::Approx(centre.x));
    CHECK(lands.y == doctest::Approx(centre.y));

    // The jitter keeps the sample within half a render texel of the centre.
    CHECK(std::abs(seen.x - centre.x) * width < 0.5f);
    CHECK(std::abs(seen.y - centre.y) * height < 0.5f);
}

TEST_CASE("temporal upscaler: over the jitter sequence every output pixel of a half-scale render gets a near sample")
{
    // At render scale 0.5 each render texel covers 2x2 output pixels. Over
    // the jitter sequence, the samples of one texel must come within half an
    // output pixel of each of the four, so each fills in with a high weight
    // rather than leaning on the history forever.
    constexpr uint32_t render = 160;
    constexpr uint32_t output = 320;
    for (int oy = 0; oy < 2; ++oy)
    {
        for (int ox = 0; ox < 2; ++ox)
        {
            const math::vec2 pixel_uv{(20.0f + static_cast<float>(ox) + 0.5f) / output,
                                      (20.0f + static_cast<float>(oy) + 0.5f) / output};
            float best = 0.0f;
            for (uint64_t frame = 0; frame < re::taa_jitter_period; ++frame)
            {
                const math::vec2 jitter = re::taa_jitter_ndc(frame, render, render);
                const math::vec2 seen = re::jittered_sample_uv({10.0f, 10.0f}, render, render, jitter);
                const math::vec2 distance{(pixel_uv.x - seen.x) * output, (pixel_uv.y - seen.y) * output};
                best = std::max(best, re::upsample_weight(distance));
            }
            CAPTURE(ox);
            CAPTURE(oy);
            CHECK(best > 0.5f);
        }
    }
}
