// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// The first level of the reflection history
// (rendering_engine::screen_space_reflection_pass): this frame's HDR scene
// colour as the scene stage left it, in rgb, and the view depth of the
// scene depth beneath it, linearised through the frame's lens, in a. The
// next frame's lit materials trace their screen-space reflections through
// it. Both are held to what rgba16f stores.

#include "include/screen_space_reflection_trace.hlsli"

struct HistoryParams
{
    float4 lens; // rendering_engine::screen_space_reflection_lens
};

[[vk::binding(0, 0)]] ConstantBuffer<HistoryParams> u_params;
[[vk::binding(1, 0)]] Texture2D sceneColor;
[[vk::binding(2, 0)]] Texture2D sceneDepth;
[[vk::binding(3, 0)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> history;

// The largest finite value rgba16f holds, rounded down.
static const float HALF_MAX = 65000.0;

[numthreads(8, 8, 1)]
void cs_main(uint3 dispatch_id : SV_DispatchThreadID)
{
    uint width;
    uint height;
    history.GetDimensions(width, height);
    int2 texel = int2(dispatch_id.xy);
    if (any(texel >= int2(width, height)))
    {
        return;
    }
    float3 color = sceneColor.Load(int3(texel, 0)).rgb;
    // A NaN or a negative colour reflects as black.
    color = select(color >= 0.0, min(color, (float3)HALF_MAX), (float3)0.0);
    float depth = sceneDepth.Load(int3(texel, 0)).r;
    float viewDepth = clamp(ssr_view_depth(depth, u_params.lens), 0.0, HALF_MAX);
    history[texel] = float4(color, viewDepth);
}
