// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// The tools' overlay of the variable shading rates
// (rendering_engine/passes/post/variable_rate_shading_pass.hpp): a
// fullscreen triangle over the tonemapped image colouring each pixel by
// the rate of its tile, as the classification pass last wrote it into its
// buffer of four rate texels a word, in the colours of
// rendering_engine::vrs_overlay_color: clear at full rate, yellow where a
// fragment covers two pixels, orange at four and red at eight and sixteen.

#include "include/fullscreen.hlsli"

struct VariableRateShadingOverlay
{
    // The tile size in pixels, the scene's width and height in pixels,
    // and its width in tiles.
    float4 size;
};

[[vk::binding(0, 0)]] ConstantBuffer<VariableRateShadingOverlay> u_overlay;
[[vk::binding(1, 0)]] StructuredBuffer<uint> rates;

float4 ps_main(fullscreen_varyings input) : SV_Target0
{
    float tile = max(u_overlay.size.x, 1.0);
    uint2 pixel = uint2(saturate(input.texCoord) * u_overlay.size.yz);
    uint2 cell = min(pixel / uint(tile), uint2(uint(u_overlay.size.w) - 1u, 0xffffu));
    uint texel = cell.y * uint(u_overlay.size.w) + cell.x;
    uint rate = (rates[texel >> 2u] >> ((texel & 3u) * 8u)) & 0xffu;
    float pixels = float((1u << ((rate >> 2u) & 3u)) * (1u << (rate & 3u)));
    if (pixels <= 1.0)
    {
        discard;
    }
    float coarseness = min((pixels - 1.0) / 7.0, 1.0);
    return float4(1.0, 1.0 - 0.85 * coarseness, 0.0, 0.25 + 0.2 * coarseness);
}
