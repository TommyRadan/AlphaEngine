// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// The reference path tracer's image (rendering_engine/passes/path_tracer_pass.hpp):
// a fullscreen triangle over the view's scene colour, each pixel the
// average of the paths passes/path_trace.hlsl added to its sum.

#include "include/fullscreen.hlsli"

struct PathTraceResolve
{
    // The image's width in pixels.
    uint4 size;
};

[[vk::binding(0, 0)]] ConstantBuffer<PathTraceResolve> u_resolve;
[[vk::binding(1, 0)]] StructuredBuffer<float4> u_accumulation;

float4 ps_main(fullscreen_varyings input) : SV_Target0
{
    uint2 pixel = uint2(input.position.xy);
    float4 held = u_accumulation[pixel.y * u_resolve.size.x + pixel.x];
    float3 average = held.w > 0.0 ? held.rgb / held.w : float3(0.0, 0.0, 0.0);
    return float4(average, 1.0);
}
