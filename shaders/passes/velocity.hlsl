// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include "include/bindings.hlsli"
#include "include/fullscreen.hlsli"

// Reconstructs each pixel's previous-frame screen position from depth.
// The depth was rasterised with the projection offset by this frame's
// temporal-AA jitter, so the pixel's clip-space point (NDC xy from the
// UV, NDC z straight from the depth buffer, which stores it unchanged in
// [0, 1]) is first moved back by that jitter: that is the surface's
// true, unjittered position. It is then pushed through the baked
// reprojection matrix prevViewProj * inverse(curViewProj), both
// unjittered, which takes it to the previous frame's clip space
// directly; the perspective divide there yields the previous NDC and
// hence the previous UV. The motion vector is the delta between the two
// unjittered UVs, so the TAA resolve reads history at
// texCoord - velocity on the pixel grid it accumulates on: a static
// camera yields exactly zero motion whatever the jitter.
//
// Background pixels (depth at the far plane) reproject through the same
// matrix, so a panning or rotating camera still produces correct motion
// for the skybox. This is every pixel's camera motion; the velocity pass
// then draws the draws that moved on their own over it
// (object_velocity.hlsl). rendering_engine::reprojected_motion
// (passes/motion_vectors.hpp) is the same computation in C++.

#include "include/coordinates.hlsli"

[[vk::binding(0, 0)]] Texture2D sceneDepth;
[[vk::binding(0 + BINDING_SAMPLER_OFFSET, 0)]] SamplerState sceneDepth_sampler;

#include "include/reprojection.hlsli"

float2 ps_main(fullscreen_varyings input) : SV_Target0
{
    float depth = sceneDepth.Sample(sceneDepth_sampler, input.texCoord).r;

    // Current pixel in NDC, with the raster jitter undone (clip space
    // before the divide is the same point scaled by w, which cancels in
    // the divide below).
    float2 ndc_xy = uv_to_ndc(input.texCoord) - u_reproj.jitter.xy;
    float3 ndc = float3(ndc_xy, depth);

    float4 prev_clip = mul(u_reproj.reprojection, float4(ndc, 1.0));
    float2 prev_ndc = prev_clip.xy / prev_clip.w;

    float2 current_uv = ndc_to_uv(ndc_xy);
    float2 prev_uv = ndc_to_uv(prev_ndc);

    return current_uv - prev_uv;
}
