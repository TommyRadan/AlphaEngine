// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// The ray-traced reflections' spatial filter
// (rendering_engine::ray_traced_reflection_pass): each pixel the average of
// the accumulated history over its 5x5 neighbourhood, weighed by
// ray_traced_reflection_spatial_weight (include/ray_traced_reflection_common.hlsli):
// a Gaussian of the distance times how close each neighbour's view depth,
// normal and roughness are to the pixel's. Writes the radiance the hits
// bring in rgb and the share of rays that hit in a, which the lit materials
// blend over the probes' and the environment's reflection
// (include/ray_traced_reflections.hlsli).

#include "include/ray_traced_reflection_common.hlsli"
#include "include/surface_target.hlsli"

[[vk::binding(0, 0)]] Texture2D history;
[[vk::binding(1, 0)]] Texture2D historyDepth;
[[vk::binding(2, 0)]] Texture2D surfaceTarget;
[[vk::binding(3, 0)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> filtered;

[numthreads(8, 8, 1)]
void cs_main(uint3 dispatch_id : SV_DispatchThreadID)
{
    uint width;
    uint height;
    filtered.GetDimensions(width, height);
    int2 size = int2(width, height);
    int2 pixel = int2(dispatch_id.xy);
    if (any(pixel >= size))
    {
        return;
    }
    float centreDepth = historyDepth.Load(int3(pixel, 0)).r;
    float4 centreSurface = surfaceTarget.Load(int3(pixel, 0));
    if (centreDepth <= 0.0 || centreSurface.w < 0.5)
    {
        filtered[pixel] = float4(0.0, 0.0, 0.0, 0.0);
        return;
    }
    float3 centreNormal = surface_normal_decode(centreSurface.xy);
    float4 sum = float4(0.0, 0.0, 0.0, 0.0);
    float weights = 0.0;
    for (int y = -2; y <= 2; ++y)
    {
        for (int x = -2; x <= 2; ++x)
        {
            int2 at = clamp(pixel + int2(x, y), int2(0, 0), size - 1);
            float4 neighbour = surfaceTarget.Load(int3(at, 0));
            float weight = ray_traced_reflection_spatial_weight(centreDepth,
                                                                centreNormal,
                                                                centreSurface.z,
                                                                historyDepth.Load(int3(at, 0)).r,
                                                                surface_normal_decode(neighbour.xy),
                                                                neighbour.z,
                                                                length(float2(x, y)));
            sum += weight * history.Load(int3(at, 0));
            weights += weight;
        }
    }
    float4 average = weights > 0.0 ? sum / weights : float4(0.0, 0.0, 0.0, 0.0);
    float share = average.a;
    filtered[pixel] = float4(share > 1e-4 ? average.rgb / share : float3(0.0, 0.0, 0.0), share);
}
