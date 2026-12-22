// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// The ray-traced reflections a lit material takes in place of the
// screen-space trace (rendering_engine::ray_traced_reflection_pass): the
// filtered result at each pixel, the radiance the hits brought in rgb and
// the share of rays that hit in a, and the view depth each pixel was traced
// at in r, which the scene pass binds in its per-frame group. A fragment
// whose own view depth differs (a transparent surface over the traced one)
// and a frame the pass does not run (the stand-in holds a depth of 0)
// keep the screen-space reflections.
#ifndef AE_RAY_TRACED_REFLECTIONS_HLSLI
#define AE_RAY_TRACED_REFLECTIONS_HLSLI

#include "include/bindings.hlsli"
#include "include/coordinates.hlsli"
#include "include/per_frame.hlsli"
#include "include/ray_traced_reflection_common.hlsli"

[[vk::binding(BINDING_RAY_TRACED_REFLECTIONS, 0)]] Texture2D ray_traced_reflections;
[[vk::binding(BINDING_RAY_TRACED_REFLECTION_DEPTH, 0)]] Texture2D ray_traced_reflection_depth;

// rendering_engine::ray_traced_reflection_cutoff and _fade.
static const float ray_traced_reflection_cutoff_roughness = 0.6;
static const float ray_traced_reflection_fade_band = 0.1;

// Whether the trace reached the fragment at worldPosition, of perceptual
// roughness: its pixel, through the view's jittered projection as the
// depth pre-pass drew it, was traced at its view depth below the cutoff.
// Then `radiance` is what the hits brought, `hit` the share of rays that
// hit and `weight` how much the trace takes over (the cutoff's fade). Never
// on the reduced lit path (AE_REDUCED_LIT, include/lit_shading.hlsli).
bool ray_traced_reflection(float3 worldPosition, float roughness, out float3 radiance, out float hit, out float weight)
{
    radiance = float3(0.0, 0.0, 0.0);
    hit = 0.0;
#ifdef AE_REDUCED_LIT
    weight = 0.0;
    return false;
#else
    weight = ray_traced_reflection_weight(roughness, ray_traced_reflection_cutoff_roughness, ray_traced_reflection_fade_band);
    if (weight <= 0.0)
    {
        return false;
    }
    uint width;
    uint height;
    ray_traced_reflection_depth.GetDimensions(width, height);
    float4 clip = mul(u_frame.viewProjectionMatrix, float4(worldPosition, 1.0));
    if (clip.w <= 0.0)
    {
        return false;
    }
    float2 uv = ndc_to_uv(clip.xy / clip.w);
    int2 pixel = clamp(int2(uv * float2(width, height)), int2(0, 0), int2(width, height) - 1);
    float traced = ray_traced_reflection_depth.Load(int3(pixel, 0)).r;
    if (traced <= 0.0 || abs(traced - clip.w) > 0.02 * clip.w + 0.01)
    {
        return false;
    }
    float4 result = ray_traced_reflections.Load(int3(pixel, 0));
    radiance = result.rgb;
    hit = result.a;
    return true;
#endif
}

#endif // AE_RAY_TRACED_REFLECTIONS_HLSLI
