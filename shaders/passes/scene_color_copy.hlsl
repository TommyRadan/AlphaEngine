// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// The first level of the scene colour copy
// (rendering_engine::scene_color_copy): the view's HDR scene colour as the
// opaque queue left it, texel for texel, which the transmissive surfaces
// refract. A NaN or a negative colour is copied as black, and every colour
// is held to what rgba16f stores. The alpha keeps one minus the depth the
// queue left (0 where it drew nothing), which include/scene_color_copy.hlsli
// turns into the view depth behind a surface.

#include "include/bindings.hlsli"

[[vk::binding(BINDING_SCENE_COLOR_COPY_SOURCE, 0)]] Texture2D sceneColor;
[[vk::binding(BINDING_SCENE_COLOR_COPY_TARGET, 0)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> target;
[[vk::binding(BINDING_SCENE_COLOR_COPY_DEPTH, 0)]] Texture2D sceneDepth;

// The largest finite value rgba16f holds, rounded down.
static const float HALF_MAX = 65000.0;

[numthreads(8, 8, 1)]
void cs_main(uint3 dispatch_id : SV_DispatchThreadID)
{
    uint width;
    uint height;
    target.GetDimensions(width, height);
    int2 texel = int2(dispatch_id.xy);
    if (any(texel >= int2(width, height)))
    {
        return;
    }
    float3 color = sceneColor.Load(int3(texel, 0)).rgb;
    color = select(color >= 0.0, min(color, (float3)HALF_MAX), (float3)0.0);
    float depth = saturate(sceneDepth.Load(int3(texel, 0)).r);
    target[texel] = float4(color, 1.0 - depth);
}
