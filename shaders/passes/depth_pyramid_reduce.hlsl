// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// Builds one level of the depth pyramid from the level above it (see
// rendering_engine::depth_pyramid): each texel holds the farthest depth of
// the texels it covers, 2x2 of them, and, along an odd edge of the level
// above, the extra row or column that would otherwise belong to no texel,
// so every texel of the level above is under some texel of this one.

#include "include/bindings.hlsli"
#include "include/depth_utils.hlsli"

[[vk::binding(BINDING_DEPTH_PYRAMID_PREVIOUS, 0)]] [[vk::image_format("r32f")]] RWTexture2D<float> previous;
[[vk::binding(BINDING_DEPTH_PYRAMID_TARGET, 0)]] [[vk::image_format("r32f")]] RWTexture2D<float> target;

[numthreads(8, 8, 1)]
void cs_main(uint3 dispatch_id : SV_DispatchThreadID)
{
    int2 texel = int2(dispatch_id.xy);
    uint width;
    uint height;
    target.GetDimensions(width, height);
    int2 size = int2(width, height);
    if (any(texel >= size))
    {
        return;
    }
    previous.GetDimensions(width, height);
    int2 previousSize = int2(width, height);
    int2 first = texel * 2;
    int2 last = min(first + 1, previousSize - 1);
    // The last texel of a row or column takes in the odd one out.
    if (texel.x == size.x - 1)
    {
        last.x = previousSize.x - 1;
    }
    if (texel.y == size.y - 1)
    {
        last.y = previousSize.y - 1;
    }
    float farthest = DEPTH_NEAR;
    for (int y = first.y; y <= last.y; ++y)
    {
        for (int x = first.x; x <= last.x; ++x)
        {
            farthest = depth_farthest(farthest, previous[int2(x, y)]);
        }
    }
    target[texel] = farthest;
}
