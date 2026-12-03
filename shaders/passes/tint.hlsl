// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// The colour tint of the post-tint showcase (AlphaSamples' post_tint_demo
// module): a full-screen pass registered from a game module ahead of tonemap. It
// emits the tint colour over the shared fullscreen triangle; the pipeline
// blends (zero, src_color) and writes only rgb, so every HDR texel is
// multiplied by the tint in place and its alpha is left alone.

struct Tint
{
    float4 color; // rgb = the multiplier, a unused
};

[[vk::binding(0, 0)]] ConstantBuffer<Tint> u_tint;

#include "include/fullscreen.hlsli"

float4 ps_main(fullscreen_varyings input) : SV_Target0
{
    return float4(u_tint.color.rgb, 1.0);
}
