// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// Reflection probe capture, stage 2 (rendering_engine::reflection_probe_atlas):
// one mip of the capture cube from the mip above it, each face on its own,
// each texel the average of the 2x2 it covers. The prefilter reads the
// chain to keep its few samples from aliasing.

#include "include/bindings.hlsli"

[[vk::binding(0, 0)]] [[vk::image_format("rgba16f")]] RWTexture2DArray<float4> previous;
[[vk::binding(1, 0)]] [[vk::image_format("rgba16f")]] RWTexture2DArray<float4> target;

[numthreads(8, 8, 1)]
void cs_main(uint3 dispatch_id : SV_DispatchThreadID)
{
    uint width;
    uint height;
    uint layers;
    target.GetDimensions(width, height, layers);
    if (dispatch_id.x >= width || dispatch_id.y >= height)
    {
        return;
    }
    uint2 first = dispatch_id.xy * 2u;
    uint face = dispatch_id.z;
    float4 sum = previous[uint3(first, face)] + previous[uint3(first + uint2(1u, 0u), face)] +
                 previous[uint3(first + uint2(0u, 1u), face)] + previous[uint3(first + uint2(1u, 1u), face)];
    target[uint3(dispatch_id.xy, face)] = sum * 0.25;
}
