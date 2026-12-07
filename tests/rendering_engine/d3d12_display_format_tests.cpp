// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <rendering_engine/gpu/backend/d3d12/d3d12_swapchain.hpp>

namespace
{
    namespace gpu = rendering_engine::gpu;
    namespace d3d12 = rendering_engine::gpu::backend::d3d12;
} // namespace

TEST_CASE("d3d12 swapchain: each display encoding presents in its format and colour space")
{
    const d3d12::d3d12_display_format sdr = d3d12::d3d12_display_format_for(gpu::display_encoding::sdr);
    CHECK(sdr.format == DXGI_FORMAT_B8G8R8A8_UNORM);
    CHECK(sdr.color_space == DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709);

    const d3d12::d3d12_display_format hdr10 = d3d12::d3d12_display_format_for(gpu::display_encoding::hdr10);
    CHECK(hdr10.format == DXGI_FORMAT_R10G10B10A2_UNORM);
    CHECK(hdr10.color_space == DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020);

    const d3d12::d3d12_display_format scrgb = d3d12::d3d12_display_format_for(gpu::display_encoding::scrgb);
    CHECK(scrgb.format == DXGI_FORMAT_R16G16B16A16_FLOAT);
    CHECK(scrgb.color_space == DXGI_COLOR_SPACE_RGB_FULL_G10_NONE_P709);
}
