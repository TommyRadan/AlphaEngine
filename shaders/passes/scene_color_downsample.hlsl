// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// One further level of the scene colour copy
// (rendering_engine::scene_color_copy) from the level above it: the average
// colour of the texels each texel covers, which a rough transmissive
// surface reads what lies behind it through. A texel covers 2x2 texels
// above it and, along an odd edge, the extra row or column too.

#include "include/bindings.hlsli"

[[vk::binding(BINDING_SCENE_COLOR_COPY_PREVIOUS, 0)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> previous;
[[vk::binding(BINDING_SCENE_COLOR_COPY_TARGET, 0)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> target;

[numthreads(8, 8, 1)]
void cs_main(uint3 dispatch_id : SV_DispatchThreadID)
{
    uint width;
    uint height;
    target.GetDimensions(width, height);
    int2 size = int2(width, height);
    int2 texel = int2(dispatch_id.xy);
    if (any(texel >= size))
    {
        return;
    }
    previous.GetDimensions(width, height);
    int2 previousSize = int2(width, height);
    int2 first = texel * 2;
    int2 last = min(first + 1, previousSize - 1);
    if (texel.x == size.x - 1)
    {
        last.x = previousSize.x - 1;
    }
    if (texel.y == size.y - 1)
    {
        last.y = previousSize.y - 1;
    }
    float3 color = (float3)0.0;
    float count = 0.0;
    for (int y = first.y; y <= last.y; ++y)
    {
        for (int x = first.x; x <= last.x; ++x)
        {
            color += previous[int2(x, y)].rgb;
            count += 1.0;
        }
    }
    target[texel] = float4(color / count, 1.0);
}
