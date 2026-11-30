// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#version 450

// The light cluster heat map (rendering_engine::light_cluster_heatmap_pass):
// over every pixel the scene drew, the number of lights its cluster lists,
// as a colour from dark blue (none) through cyan, green and yellow to red
// (HEATMAP_FULL_SCALE lights or more), and white where the cluster is
// full and dropped lights. The pixel's view-space position is unprojected
// from the scene depth through the jittered projection it was drawn with,
// and its cluster found as the lit materials find it. Sky pixels are left
// alone.

#include "include/bindings.glsl"
#include "include/coordinates.glsl"
#include "include/per_frame.glsl"
#include "include/light_clusters.glsl"

const float HEATMAP_FULL_SCALE = 32.0;
const float HEATMAP_OPACITY = 0.7;

layout(location = 0) in vec2 texCoord;
layout(location = 0) out vec4 fragColor;

layout(set = 1, binding = 0) uniform texture2D sceneDepth_texture;
layout(set = 1, binding = 0 + BINDING_SAMPLER_OFFSET) uniform sampler sceneDepth_sampler;
#define sceneDepth sampler2D(sceneDepth_texture, sceneDepth_sampler)

vec3 heat(float t)
{
    const vec3 stops[5] = vec3[5](vec3(0.05, 0.05, 0.35),
                                  vec3(0.0, 0.7, 1.0),
                                  vec3(0.1, 0.9, 0.2),
                                  vec3(1.0, 0.9, 0.0),
                                  vec3(1.0, 0.1, 0.0));
    float scaled = clamp(t, 0.0, 1.0) * 4.0;
    int index = min(int(scaled), 3);
    return mix(stops[index], stops[index + 1], scaled - float(index));
}

void main()
{
    ivec2 size = textureSize(sceneDepth, 0);
    ivec2 texel = clamp(ivec2(texCoord * vec2(size)), ivec2(0), size - 1);
    float depth = texelFetch(sceneDepth, texel, 0).r;
    if (depth >= 1.0)
    {
        discard;
    }

    vec4 view = u_frame.inverseProjectionMatrix * vec4(uv_to_ndc(texCoord), depth, 1.0);
    uint cluster = light_cluster_index(view.xyz / view.w);
    uint count = light_clusters[cluster].y;
    vec3 colour = count >= u_light_clusters.grid.w ? vec3(1.0) : heat(float(count) / HEATMAP_FULL_SCALE);
    fragColor = vec4(colour, HEATMAP_OPACITY);
}
