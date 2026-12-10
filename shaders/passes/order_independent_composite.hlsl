// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include "include/bindings.hlsli"
#include "include/fullscreen.hlsli"

// The composite of weighted blended order-independent transparency
// (order_independent_transparency_pass, include/order_independent.hlsli):
// the weighted average of the colours the transparent surfaces accumulated,
// with an alpha of one minus the product of their transparencies (the
// exponential of their summed optical depth), which the pipeline blends over
// the scene colour as straight alpha. A pixel no surface covered keeps its
// optical depth of 0 and is left as it was. The targets match the scene
// colour's size, so each pixel fetches its own texel.
// rendering_engine::order_independent_composite
// (passes/order_independent_transparency.hpp) is the C++ twin.

[[vk::binding(0, 0)]] Texture2D accumulation;
[[vk::binding(1, 0)]] Texture2D optical_depth;

float4 ps_main(fullscreen_varyings input) : SV_Target0
{
    int3 texel = int3(int2(input.position.xy), 0);
    float depth = optical_depth.Load(texel).r;
    if (depth <= 0.0)
    {
        discard;
    }
    float transparency = exp(-depth);
    float4 sum = accumulation.Load(texel);
    // A sum past the half floats' range has no average left to take: it
    // reads as white, as bright as the surfaces' weights are large.
    // An infinite channel, from the bit pattern: WGSL has no isinf().
    float3 average = any((asuint(sum) & 0x7fffffffu) == 0x7f800000u) ? ((float3)(1.0)) : sum.rgb / max(sum.a, 1e-5);
    return float4(average, 1.0 - transparency);
}
