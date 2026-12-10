// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// The surface cache's radiance atlas drawn over a square of the tonemapped
// image (rendering_engine::surface_cache_debug_pass): each texel's light
// through x / (1 + x), and the texels no surface was captured into a dark
// grey, so the cards' tiles show where the cache holds them.

#include "include/fullscreen.hlsli"

[[vk::binding(0, 0)]] Texture2D<float4> radiance;

float4 ps_main(fullscreen_varyings input) : SV_Target0
{
    uint width;
    uint height;
    radiance.GetDimensions(width, height);
    int2 texel = min(int2(input.texCoord * float2(width, height)), int2(width, height) - 1);
    float4 light = radiance.Load(int3(texel, 0));
    if (light.a < 0.5)
    {
        return float4(0.08, 0.08, 0.08, 1.0);
    }
    return float4(light.rgb / (1.0 + light.rgb), 1.0);
}
