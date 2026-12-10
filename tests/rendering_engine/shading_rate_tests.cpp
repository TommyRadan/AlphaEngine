// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cstdint>

#include <rendering_engine/gpu/device.hpp>
#include <rendering_engine/gpu/render_target.hpp>
#include <rendering_engine/gpu/shading_rate.hpp>

namespace
{
    namespace gpu = rendering_engine::gpu;
} // namespace

TEST_CASE("shading rate: each rate encodes its block as both APIs' image texels do")
{
    // D3D12_SHADING_RATE and Vulkan's fragment shading rate attachment
    // texels: (log2(width) << 2) | log2(height).
    CHECK(gpu::shading_rate_texel(gpu::shading_rate::r1x1) == 0x0);
    CHECK(gpu::shading_rate_texel(gpu::shading_rate::r1x2) == 0x1);
    CHECK(gpu::shading_rate_texel(gpu::shading_rate::r2x1) == 0x4);
    CHECK(gpu::shading_rate_texel(gpu::shading_rate::r2x2) == 0x5);
    CHECK(gpu::shading_rate_texel(gpu::shading_rate::r2x4) == 0x6);
    CHECK(gpu::shading_rate_texel(gpu::shading_rate::r4x2) == 0x9);
    CHECK(gpu::shading_rate_texel(gpu::shading_rate::r4x4) == 0xa);

    for (const gpu::shading_rate rate : {gpu::shading_rate::r1x1,
                                         gpu::shading_rate::r1x2,
                                         gpu::shading_rate::r2x1,
                                         gpu::shading_rate::r2x2,
                                         gpu::shading_rate::r2x4,
                                         gpu::shading_rate::r4x2,
                                         gpu::shading_rate::r4x4})
    {
        CAPTURE(static_cast<int>(rate));
        CHECK(gpu::make_shading_rate(gpu::shading_rate_width(rate), gpu::shading_rate_height(rate)) == rate);
    }
    CHECK(gpu::shading_rate_width(gpu::shading_rate::r4x2) == 4u);
    CHECK(gpu::shading_rate_height(gpu::shading_rate::r4x2) == 2u);
}

TEST_CASE("shading rate: sizes no rate names come to the nearest rate within them")
{
    // 1x4 and 4x1 are no rate: the long side gives up a step.
    CHECK(gpu::make_shading_rate(1, 4) == gpu::shading_rate::r1x2);
    CHECK(gpu::make_shading_rate(4, 1) == gpu::shading_rate::r2x1);
    // A side past 4 is 4, and 3 is 2.
    CHECK(gpu::make_shading_rate(8, 8) == gpu::shading_rate::r4x4);
    CHECK(gpu::make_shading_rate(3, 3) == gpu::shading_rate::r2x2);
    CHECK(gpu::make_shading_rate(0, 0) == gpu::shading_rate::r1x1);
}

TEST_CASE("shading rate: a device without the larger rates shades them at 2x2 at most")
{
    CHECK(gpu::supported_shading_rate(gpu::shading_rate::r4x4, false) == gpu::shading_rate::r2x2);
    CHECK(gpu::supported_shading_rate(gpu::shading_rate::r2x4, false) == gpu::shading_rate::r2x2);
    CHECK(gpu::supported_shading_rate(gpu::shading_rate::r4x2, false) == gpu::shading_rate::r2x2);
    CHECK(gpu::supported_shading_rate(gpu::shading_rate::r2x1, false) == gpu::shading_rate::r2x1);
    CHECK(gpu::supported_shading_rate(gpu::shading_rate::r4x4, true) == gpu::shading_rate::r4x4);
}

TEST_CASE("shading rate: the image covers the target in whole tiles, square within the device's range")
{
    CHECK(gpu::shading_rate_image_extent(1920, 16) == 120u);
    CHECK(gpu::shading_rate_image_extent(1080, 16) == 68u);
    CHECK(gpu::shading_rate_image_extent(1, 8) == 1u);
    CHECK(gpu::shading_rate_image_extent(640, 0) == 0u);

    // Vulkan's range of texel sizes: the smallest square within it.
    CHECK(gpu::shading_rate_square_tile(8, 8, 32, 32) == 8u);
    CHECK(gpu::shading_rate_square_tile(16, 8, 32, 32) == 16u);
    CHECK(gpu::shading_rate_square_tile(6, 6, 32, 32) == 8u);
    // No square fits: a minimum taller than the maximum is wide, or none.
    CHECK(gpu::shading_rate_square_tile(16, 8, 32, 8) == 0u);
    CHECK(gpu::shading_rate_square_tile(0, 0, 0, 0) == 0u);
}

TEST_CASE("shading rate: a device reports none unless its backend finds it, and a pass reads no image by default")
{
    const gpu::device_features features{};
    CHECK_FALSE(features.variable_rate_shading);
    CHECK_FALSE(features.shading_rate_image);
    CHECK(features.shading_rate_tile_size == 0u);
    CHECK_FALSE(features.shading_rate_4x4);
    const gpu::render_pass_descriptor pass{};
    CHECK_FALSE(pass.shading_rate_image.valid());
}
