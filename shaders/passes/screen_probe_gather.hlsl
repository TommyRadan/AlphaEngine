// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// Gathers the screen probes' light into each pixel
// (rendering_engine/lighting/screen_probes.hpp, whose CPU twins these are):
// the irradiance about the pixel's normal of the four probes around it, each
// weighted bilinearly and by how near its depth lies to the pixel's, over
// pi, the light the lit materials multiply their albedo by
// (include/baked_lighting.hlsli's scene_diffuse_irradiance), with 1 in
// alpha; a pixel with no surface, or no probe near its depth, writes 0 in
// alpha and keeps the baked light.

#include "include/coordinates.hlsli"
#include "include/depth_utils.hlsli"
#include "include/global_distance_field_layout.hlsli"
#include "include/surface_target.hlsli"

static const uint PROBE_SPACING = 16u;
static const float PI = 3.14159265;

struct ProbeParams
{
    float4x4 inverseViewProjection;
    float4x4 view;
    float4x4 rotation;
    uint4 grid;
    float4 sky;
    float4 history;
    GlobalDistanceFieldParams field;
};

struct Probe
{
    float4 red;
    float4 green;
    float4 blue;
    float4 depth;
};

[[vk::binding(0, 0)]] ConstantBuffer<ProbeParams> u_params;
[[vk::binding(1, 0)]] Texture2D<float4> sceneDepth;
[[vk::binding(2, 0)]] Texture2D<float4> surfaceTarget;
[[vk::binding(3, 0)]] StructuredBuffer<Probe> u_probes;
[[vk::binding(4, 0)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> irradiance;

// rendering_engine::screen_probe_irradiance of one channel.
float channel_irradiance(float4 sh, float3 n)
{
    float4 basis = float4(0.282095, 0.488603 * n.y, 0.488603 * n.z, 0.488603 * n.x);
    float e = PI * sh.x * basis.x + (2.0 * PI / 3.0) * dot(sh.yzw, basis.yzw);
    return max(e, 0.0);
}

// rendering_engine::screen_probe_depth_weight.
float depth_weight(float pixelDepth, float probeDepth)
{
    float tolerance = max(0.1 * abs(pixelDepth), 1e-4);
    return max(0.0, 1.0 - abs(pixelDepth - probeDepth) / tolerance);
}

[numthreads(8, 8, 1)]
void cs_main(uint3 id : SV_DispatchThreadID)
{
    uint2 size = u_params.grid.zw;
    if (any(id.xy >= size))
    {
        return;
    }
    float depth = sceneDepth.Load(int3(id.xy, 0)).r;
    float4 surface = surfaceTarget.Load(int3(id.xy, 0));
    if (depth_is_background(depth) || surface.w < 0.5)
    {
        irradiance[id.xy] = float4(0.0, 0.0, 0.0, 0.0);
        return;
    }
    float2 uv = (float2(id.xy) + 0.5) / float2(size);
    float3 p = unproject_point(u_params.inverseViewProjection, uv_to_ndc(uv), depth);
    float pixelDepth = abs(mul(u_params.view, float4(p, 1.0)).z);
    float3 n = surface_normal_decode(surface.xy);

    // The probes around the pixel: their tiles' centres, bilinearly.
    float2 cell = (float2(id.xy) + 0.5) / float(PROBE_SPACING) - 0.5;
    int2 low = int2(floor(cell));
    float2 f = cell - float2(low);
    int2 last = int2(u_params.grid.xy) - 1;
    float3 sum = float3(0.0, 0.0, 0.0);
    float weights = 0.0;
    for (uint corner = 0u; corner < 4u; ++corner)
    {
        int2 offset = int2(corner & 1u, corner >> 1u);
        int2 probeCell = clamp(low + offset, int2(0, 0), last);
        Probe probe = u_probes[probeCell.y * u_params.grid.x + probeCell.x];
        if (probe.depth.w < 0.5)
        {
            continue;
        }
        float bilinear = (offset.x == 1 ? f.x : 1.0 - f.x) * (offset.y == 1 ? f.y : 1.0 - f.y);
        float w = bilinear * depth_weight(pixelDepth, probe.depth.x) + 1e-4 * depth_weight(pixelDepth, probe.depth.x);
        if (w <= 0.0)
        {
            continue;
        }
        sum += w * float3(channel_irradiance(probe.red, n),
                          channel_irradiance(probe.green, n),
                          channel_irradiance(probe.blue, n));
        weights += w;
    }
    if (weights <= 1e-5)
    {
        irradiance[id.xy] = float4(0.0, 0.0, 0.0, 0.0);
        return;
    }
    irradiance[id.xy] = float4(sum / weights / PI, 1.0);
}
