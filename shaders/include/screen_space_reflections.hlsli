// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// The screen-space reflections a lit material traces
// (rendering_engine::screen_space_reflection_pass): the view's reflection
// history, the previous frame's scene colour with its view depth, which the
// scene pass binds in its per-frame group (set 0), and the traces' settings,
// which ride in the per-frame block. While the pass does not run, the
// settings say the history holds nothing and every fragment keeps the
// reflection it had.
#ifndef AE_SCREEN_SPACE_REFLECTIONS_HLSLI
#define AE_SCREEN_SPACE_REFLECTIONS_HLSLI

#include "include/bindings.hlsli"
#include "include/per_frame.hlsli"
#include "include/screen_space_reflection_trace.hlsli"

[[vk::binding(BINDING_SCREEN_SPACE_REFLECTION_HISTORY, 0)]] Texture2D screen_space_reflection_history;
[[vk::binding(BINDING_SCREEN_SPACE_REFLECTION_HISTORY + BINDING_SAMPLER_OFFSET, 0)]] SamplerState
    screen_space_reflection_history_sampler;

// The specular radiance reflected along R at worldPosition for a surface
// of perceptual roughness: what the trace through the previous frame met,
// read at the mip the roughness blurs it to, blended over `fallback` (the
// probes' and the environment's) by the hit's weight; `fallback` alone
// where the trace misses, and on the reduced lit path (AE_REDUCED_LIT,
// include/lit_shading.hlsli), which traces nothing.
float3 screen_space_reflections(float3 worldPosition, float3 R, float roughness, float3 fallback)
{
#ifdef AE_REDUCED_LIT
    return fallback;
#else
    ScreenSpaceReflectionParams params;
    params.trace = u_frame.reflectionTrace;
    params.history = u_frame.reflectionHistory;
    params.lens = u_frame.reflectionLens;
    if (params.history.x < 0.5 || roughness >= params.trace.z)
    {
        return fallback;
    }
    float4 clipStart = mul(u_frame.prevViewProjectionMatrix, float4(worldPosition, 1.0));
    float4 clipEnd = mul(u_frame.prevViewProjectionMatrix, float4(worldPosition + R * params.trace.x, 1.0));
    // The history was drawn through the previous frame's jittered
    // projection: its jitter moves clip x and y by jitter times w.
    clipStart.xy += u_frame.jitter.zw * clipStart.w;
    clipEnd.xy += u_frame.jitter.zw * clipEnd.w;
    float3 start;
    float3 end;
    if (!ssr_clip(clipStart, clipEnd, start, end))
    {
        return fallback;
    }
    float2 hitUv;
    float hitDistance;
    if (!ssr_trace(screen_space_reflection_history, params, start, end, hitUv, hitDistance))
    {
        return fallback;
    }
    float weight = ssr_confidence(hitUv, roughness, params.trace.z);
    if (weight <= 0.0)
    {
        return fallback;
    }
    float mip = ssr_mip(roughness, hitDistance, params.history.y);
    float3 reflected =
        screen_space_reflection_history.SampleLevel(screen_space_reflection_history_sampler, hitUv, mip).rgb;
    return lerp(fallback, reflected, weight);
#endif
}

#endif // AE_SCREEN_SPACE_REFLECTIONS_HLSLI
