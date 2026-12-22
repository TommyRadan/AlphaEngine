// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// Ground-truth ambient occlusion, stage 3 of 3
// (rendering_engine::ambient_occlusion_pass): the bilateral upsample to
// full resolution. Each pixel gathers the 3x3 accumulated texels around the
// one of its 2x2 block, weighted by a Gaussian of their distance from it
// and by how closely the view depth each texel stands for matches the
// pixel's own, so the occlusion neither bleeds across a silhouette nor
// keeps the half-resolution noise; with no texel of its surface around it a
// pixel takes the closest in depth. Writes the visibility raised to the
// intensity (ambient_occlusion_shade) and the pixel's view depth, which the
// lit materials compare their own with before they darken by it
// (include/ambient_occlusion.hlsli).

#include "include/bindings.hlsli"
#include "include/gtao.hlsli"

[[vk::binding(0, 0)]] ConstantBuffer<AmbientOcclusion> u_params;
[[vk::binding(1, 0)]] Texture2D accumulated;
[[vk::binding(2, 0)]] Texture2D sceneDepth;
[[vk::binding(3, 0)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> occlusion;

// The relative view-depth difference at which a texel's weight reaches 0.
static const float DEPTH_TOLERANCE = 0.1;

[numthreads(8, 8, 1)]
void cs_main(uint3 dispatch_id : SV_DispatchThreadID)
{
    uint width;
    uint height;
    occlusion.GetDimensions(width, height);
    int2 fullSize = int2(width, height);
    int2 pixel = int2(dispatch_id.xy);
    if (any(pixel >= fullSize))
    {
        return;
    }
    float depth = sceneDepth.Load(int3(pixel, 0)).r;
    if (depth_is_background(depth))
    {
        occlusion[pixel] = float4(1.0, GTAO_FAR, 0.0, 1.0);
        return;
    }
    float2 uv = ((float2)(pixel) + 0.5) / (float2)(fullSize);
    float viewDepth = -gtao_view_position(u_params, uv, depth).z;

    accumulated.GetDimensions(width, height);
    int2 halfSize = int2(width, height);
    int2 centre = pixel / 2;

    float sum = 0.0;
    float weightSum = 0.0;
    float closest = 1.0;
    float closestDelta = 3.0e38;
    for (int y = -1; y <= 1; ++y)
    {
        for (int x = -1; x <= 1; ++x)
        {
            int2 tap = clamp(centre + int2(x, y), int2(0, 0), halfSize - 1);
            float4 texel = accumulated.Load(int3(tap, 0));
            // The distance, in full-resolution pixels, to the pixel the
            // texel stands for, through a Gaussian of two pixels.
            float2 offset = (float2)(tap * 2 - pixel);
            float spatial = exp(-dot(offset, offset) / 8.0);
            float delta = abs(texel.y - viewDepth) / max(viewDepth, 1e-4);
            float weight = spatial * saturate(1.0 - delta / DEPTH_TOLERANCE);
            sum += texel.x * weight;
            weightSum += weight;
            if (delta < closestDelta)
            {
                closestDelta = delta;
                closest = texel.x;
            }
        }
    }
    float visibility = weightSum > 1e-4 ? sum / weightSum : closest;
    float intensity = u_params.settings.y;
    float shade = intensity <= 0.0 ? 1.0 : pow(saturate(visibility), intensity);
    occlusion[pixel] = float4(shade, viewDepth, 0.0, 1.0);
}
