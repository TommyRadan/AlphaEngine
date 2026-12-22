// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// Volumetric clouds, stage 2 of 3 (volumetric_clouds_pass): blends this
// frame's march into the view's cloud history, at the march's resolution.
// The clouds lie far enough that the camera's movement does not shift
// them, so each texel is reprojected by its view ray alone: the reprojection
// takes the ray of this frame's texel to its place in the previous frame's
// image (both translation-free and unjittered). The history read there is
// held to the range of the march's 3 x 3 neighbourhood, so a cloud that
// moves or a view that turns leaves no trail, and blended in by the
// history weight; a texel whose ray was outside the previous image, or a
// frame without a history, takes the march alone.

#include "include/bindings.hlsli"
#include "include/coordinates.hlsli"
#include "include/depth_utils.hlsli"
#include "include/fullscreen.hlsli"

struct cloud_temporal_params
{
    float4x4 reprojection; // this frame's clip position to the previous frame's
    float4 blend;          // x the history's weight, y 1 with a history, zw the march's texel size
};

[[vk::binding(0, 0)]] ConstantBuffer<cloud_temporal_params> u_temporal;
[[vk::binding(1, 0)]] Texture2D current;
[[vk::binding(1 + BINDING_SAMPLER_OFFSET, 0)]] SamplerState current_sampler;
[[vk::binding(2, 0)]] Texture2D history;
[[vk::binding(2 + BINDING_SAMPLER_OFFSET, 0)]] SamplerState history_sampler;

float4 ps_main(fullscreen_varyings input) : SV_Target0
{
    float2 uv = input.texCoord;
    float4 now = current.SampleLevel(current_sampler, uv, 0.0);
    if (u_temporal.blend.y <= 0.0)
    {
        return now;
    }

    float4 previous = mul(u_temporal.reprojection, float4(uv_to_ndc(uv), DEPTH_FAR, 1.0));
    if (previous.w <= 0.0)
    {
        return now;
    }
    float2 previousUv = ndc_to_uv(previous.xy / previous.w);
    if (any(previousUv < 0.0) || any(previousUv > 1.0))
    {
        return now;
    }

    float4 low = now;
    float4 high = now;
    float2 texel = u_temporal.blend.zw;
    for (int y = -1; y <= 1; ++y)
    {
        for (int x = -1; x <= 1; ++x)
        {
            float4 neighbour = current.SampleLevel(current_sampler, uv + float2(x, y) * texel, 0.0);
            low = min(low, neighbour);
            high = max(high, neighbour);
        }
    }
    float4 past = clamp(history.SampleLevel(history_sampler, previousUv, 0.0), low, high);
    return lerp(now, past, u_temporal.blend.x);
}
