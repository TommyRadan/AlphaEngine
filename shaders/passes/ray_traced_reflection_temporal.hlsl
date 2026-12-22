// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// The ray-traced reflections' temporal accumulation
// (rendering_engine::ray_traced_reflection_pass): each pixel of this frame's
// trace blended over its history, reprojected into the previous frame by the
// camera's motion and kept where the previous frame saw a surface at the
// same view depth (rendering_engine::ray_traced_reflection_history_kept),
// this frame taking 1 / (frames + 1) of it, at least 1 / max frames. The
// history holds the radiance of the hits times their share in rgb and the
// share of the rays that hit in a; its depth twin the view depth in r and
// the frames accumulated in g.

#include "include/coordinates.hlsli"
#include "include/depth_utils.hlsli"

// 160 bytes, matching pack_ray_traced_reflection_temporal_params:
//     0   float4x4 inverseViewProjection   clip to world (jittered, as rasterised)
//    64   float4x4 previousViewProjection  world to the previous frame's clip
//   128   float4 viewDepth                 the view matrix's depth row, negated
//   144   float4 settings                  x 1 while the history may be read,
//                                          y the most frames, z the depth tolerance
struct Params
{
    float4x4 inverseViewProjection;
    float4x4 previousViewProjection;
    float4 viewDepth;
    float4 settings;
};

[[vk::binding(0, 0)]] ConstantBuffer<Params> u_params;
[[vk::binding(1, 0)]] Texture2D sceneDepth;
[[vk::binding(2, 0)]] Texture2D trace;
[[vk::binding(3, 0)]] Texture2D previousHistory;
[[vk::binding(4, 0)]] Texture2D previousDepth;
[[vk::binding(5, 0)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> history;
[[vk::binding(6, 0)]] [[vk::image_format("rg32f")]] RWTexture2D<float2> historyDepth;
[[vk::binding(7, 0)]] Texture2D surfaceTarget;

[numthreads(8, 8, 1)]
void cs_main(uint3 dispatch_id : SV_DispatchThreadID)
{
    uint width;
    uint height;
    history.GetDimensions(width, height);
    int2 size = int2(width, height);
    int2 pixel = int2(dispatch_id.xy);
    if (any(pixel >= size))
    {
        return;
    }
    float depth = sceneDepth.Load(int3(pixel, 0)).r;
    float4 surface = surfaceTarget.Load(int3(pixel, 0));
    if (depth_is_background(depth) || surface.w < 0.5)
    {
        history[pixel] = float4(0.0, 0.0, 0.0, 0.0);
        historyDepth[pixel] = float2(0.0, 0.0);
        return;
    }
    float2 uv = ((float2)(pixel) + 0.5) / (float2)(size);
    float4 world = float4(unproject_point(u_params.inverseViewProjection, uv_to_ndc(uv), depth), 1.0);
    float4 current = trace.Load(int3(pixel, 0));
    float4 sample = float4(current.rgb * current.a, current.a);

    // The point's view depth now, which the history keeps for the next
    // frame, and in the previous frame, its clip w there, which the depth
    // that frame kept is held to.
    float viewDepth = dot(u_params.viewDepth, world);
    float4 previousClip = mul(u_params.previousViewProjection, world);
    float frames = 0.0;
    float4 accumulated = sample;
    if (u_params.settings.x > 0.5 && previousClip.w > 0.0)
    {
        float2 previousUv = ndc_to_uv(previousClip.xy / previousClip.w);
        if (all(previousUv >= 0.0) && all(previousUv <= 1.0))
        {
            int2 previousPixel = clamp(int2(previousUv * (float2)(size)), int2(0, 0), size - 1);
            float2 held = previousDepth.Load(int3(previousPixel, 0)).rg;
            if (held.r > 0.0 && abs(held.r - previousClip.w) <= u_params.settings.z * previousClip.w)
            {
                frames = min(held.g, u_params.settings.y - 1.0);
                float weight = 1.0 / (frames + 1.0);
                accumulated = lerp(previousHistory.Load(int3(previousPixel, 0)), sample, weight);
            }
        }
    }
    history[pixel] = accumulated;
    historyDepth[pixel] = float2(viewDepth, frames + 1.0);
}
