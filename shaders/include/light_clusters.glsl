// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// The cluster grid of clustered forward lighting (see
// rendering_engine/lighting/light_clusters.hpp): the LightClusterParams
// block, mirroring rendering_engine::gpu_light_cluster_params, and the
// mapping from a view-space position to its cluster, shared by the
// light cluster pass's compute kernel and the lit materials so the two
// always agree. Every function here matches its C++ twin in
// light_clusters.cpp.
#ifndef AE_LIGHT_CLUSTERS_GLSL
#define AE_LIGHT_CLUSTERS_GLSL

#include "include/bindings.glsl"

layout(set = 0, binding = BINDING_LIGHT_CLUSTER_PARAMS, std140) uniform LightClusterParams
{
    mat4 view;              // world to view
    mat4 projection;        // view to clip, unjittered
    mat4 inverseProjection; // clip to view, unjittered
    uvec4 grid;             // x tiles across, y tiles down, z slices, w lights per cluster
    vec4 depth;             // x near depth, y far depth, z slice scale, w slice bias
    uvec4 info;             // x local light count, y 1 for linear slices
} u_light_clusters;

// The depth slice holding view depth viewDepth, clamped to the slices.
uint light_cluster_slice(float viewDepth)
{
    float mapped = u_light_clusters.info.y != 0u ? viewDepth : log(max(viewDepth, 1e-30));
    float slice = floor(mapped * u_light_clusters.depth.z + u_light_clusters.depth.w);
    return uint(clamp(slice, 0.0, float(u_light_clusters.grid.z - 1u)));
}

// The view depth where slice `slice` begins.
float light_cluster_slice_depth(uint slice)
{
    float mapped = (float(slice) - u_light_clusters.depth.w) / u_light_clusters.depth.z;
    return u_light_clusters.info.y != 0u ? mapped : exp(mapped);
}

// The screen tile of NDC coordinate ndc along an axis of `tiles` tiles.
uint light_cluster_tile(float ndc, uint tiles)
{
    float tile = floor((ndc * 0.5 + 0.5) * float(tiles));
    return uint(clamp(tile, 0.0, float(tiles - 1u)));
}

// The cluster holding the view-space point viewPosition.
uint light_cluster_index(vec3 viewPosition)
{
    vec4 clip = u_light_clusters.projection * vec4(viewPosition, 1.0);
    uvec3 grid = u_light_clusters.grid.xyz;
    uint x = light_cluster_tile(clip.x / clip.w, grid.x);
    uint y = light_cluster_tile(clip.y / clip.w, grid.y);
    uint slice = light_cluster_slice(-viewPosition.z);
    return x + grid.x * (y + grid.y * slice);
}

#ifndef LIGHT_CLUSTERS_WRITE
// The lists the light cluster pass wrote, read by the lit materials; its
// kernel defines LIGHT_CLUSTERS_WRITE and declares them writable itself.

// x offset into light_cluster_indices, y count.
layout(set = 0, binding = BINDING_LIGHT_CLUSTERS, std430) readonly buffer LightClusters
{
    uvec2 light_clusters[];
};

// Indices into the local lights (lights.glsl), ascending within a
// cluster: its point lights first, then its spot lights.
layout(set = 0, binding = BINDING_LIGHT_CLUSTER_INDICES, std430) readonly buffer LightClusterIndices
{
    uint light_cluster_indices[];
};

// The cluster of the fragment at worldPosition: x the offset of its
// lights in light_cluster_indices, y their count.
uvec2 light_cluster(vec3 worldPosition)
{
    vec3 viewPosition = (u_light_clusters.view * vec4(worldPosition, 1.0)).xyz;
    return light_clusters[light_cluster_index(viewPosition)];
}
#endif

#endif // AE_LIGHT_CLUSTERS_GLSL
