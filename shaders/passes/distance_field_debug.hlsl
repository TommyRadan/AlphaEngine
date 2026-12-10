// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// The global distance field's debug view
// (rendering_engine::distance_field_debug_pass): each pixel's ray from the
// camera sphere-traced through the field, a hit shaded by the field's
// gradient and tinted by the level that answered, over the tonemapped
// image; a ray that leaves the clipmap or finds no surface draws nothing.

#include "include/coordinates.hlsli"
#include "include/fullscreen.hlsli"
#include "include/global_distance_field_layout.hlsli"

struct DebugParams
{
    float4x4 inverseViewProjection;
    float4 eye;
    GlobalDistanceFieldParams field;
};

[[vk::binding(0, 0)]] ConstantBuffer<DebugParams> u_debug;
[[vk::binding(1, 0)]] Texture3D<float> gdf_level0;
[[vk::binding(2, 0)]] Texture3D<float> gdf_level1;
[[vk::binding(3, 0)]] Texture3D<float> gdf_level2;
[[vk::binding(4, 0)]] Texture3D<float> gdf_level3;

#define u_gdf u_debug.field
#include "include/global_distance_field.hlsli"

static const uint DEBUG_STEPS = 160;
static const float DEBUG_FAR = 1000.0;

float4 ps_main(fullscreen_varyings input) : SV_Target0
{
    float2 ndc = uv_to_ndc(input.texCoord);
    float4 farPoint = mul(u_debug.inverseViewProjection, float4(ndc, 1.0, 1.0));
    float3 origin = u_debug.eye.xyz;
    float3 direction = normalize(farPoint.xyz / farPoint.w - origin);
    float t = 0.0;
    // The hit leaves the march through a break, not a return from inside the loop, which Tint's SPIR-V reader
    // cannot translate to WGSL (the WebGPU backend's table of variants).
    float4 colour = float4(0.0, 0.0, 0.0, 0.0);
    bool hit = false;
    for (uint step = 0; step < DEBUG_STEPS && t < DEBUG_FAR; ++step)
    {
        float3 p = origin + direction * t;
        uint level;
        float d = global_distance(p, level);
        if (level >= GDF_LEVELS)
        {
            break;
        }
        float voxel = u_gdf.windows[level].w;
        if (d < 0.5 * voxel)
        {
            float3 n = global_distance_normal(p, level);
            float lit = 0.35 + 0.65 * saturate(dot(n, normalize(float3(0.4, 0.5, 0.8))));
            const float3 tints[GDF_LEVELS] = {float3(1.0, 0.85, 0.6),
                                              float3(0.6, 1.0, 0.6),
                                              float3(0.6, 0.8, 1.0),
                                              float3(1.0, 0.6, 1.0)};
            colour = float4(tints[level] * lit, 1.0);
            hit = true;
            break;
        }
        t += max(d, 0.25 * voxel);
    }
    if (!hit)
    {
        discard;
    }
    return colour;
}
