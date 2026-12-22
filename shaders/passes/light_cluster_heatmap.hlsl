// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// The light cluster heat map (rendering_engine::light_cluster_heatmap_pass):
// over every pixel the scene drew, the number of lights its cluster lists,
// as a colour from dark blue (none) through cyan, green and yellow to red
// (HEATMAP_FULL_SCALE lights or more), and white where the cluster is
// full and dropped lights. The pixel's view-space position is unprojected
// from the scene depth through the jittered projection it was drawn with,
// and its cluster found as the lit materials find it. Sky pixels are left
// alone.

#include "include/bindings.hlsli"
#include "include/coordinates.hlsli"
#include "include/depth_utils.hlsli"
#include "include/per_frame.hlsli"
#include "include/light_clusters.hlsli"
#include "include/texture_size.hlsli"
#include "include/fullscreen.hlsli"

static const float HEATMAP_FULL_SCALE = 32.0;
static const float HEATMAP_OPACITY = 0.7;

[[vk::binding(0, 1)]] Texture2D sceneDepth;
[[vk::binding(0 + BINDING_SAMPLER_OFFSET, 1)]] SamplerState sceneDepth_sampler;

float3 heat(float t)
{
    const float3 stops[5] = {float3(0.05, 0.05, 0.35),
                             float3(0.0, 0.7, 1.0),
                             float3(0.1, 0.9, 0.2),
                             float3(1.0, 0.9, 0.0),
                             float3(1.0, 0.1, 0.0)};
    float scaled = clamp(t, 0.0, 1.0) * 4.0;
    int index = min(int(scaled), 3);
    return lerp(stops[index], stops[index + 1], scaled - float(index));
}

float4 ps_main(fullscreen_varyings input) : SV_Target0
{
    int2 size = texture_size(sceneDepth, 0);
    int2 texel = clamp(((int2)(input.texCoord * ((float2)(size)))), ((int2)(0)), size - 1);
    float depth = sceneDepth.Load(int3(texel, 0)).r;
    if (depth_is_background(depth))
    {
        discard;
    }

    uint cluster =
        light_cluster_index(unproject_point(u_frame.inverseProjectionMatrix, uv_to_ndc(input.texCoord), depth));
    uint count = light_clusters[cluster].y;
    float3 colour = count >= u_light_clusters.grid.w ? ((float3)(1.0)) : heat(float(count) / HEATMAP_FULL_SCALE);
    return float4(colour, HEATMAP_OPACITY);
}
