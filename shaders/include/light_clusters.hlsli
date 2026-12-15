// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// The cluster grid of clustered forward lighting (see
// rendering_engine/lighting/light_clusters.hpp): the LightClusterParams
// block, mirroring rendering_engine::gpu_light_cluster_params, and the
// mapping from a view-space position to its cluster, shared by the
// light cluster pass's compute kernel and the lit materials so the two
// always agree. Every function here matches its C++ twin in
// light_clusters.cpp, but for light_cluster_probe_block, whose twin is
// inline in light_clusters.hpp.
#ifndef AE_LIGHT_CLUSTERS_HLSLI
#define AE_LIGHT_CLUSTERS_HLSLI

#include "include/bindings.hlsli"

struct LightClusterParams
{
    float4x4 view;              // world to view
    float4x4 projection;        // view to clip, unjittered
    float4x4 inverseProjection; // clip to view, unjittered
    uint4 grid;                 // x tiles across, y tiles down, z slices, w lights per cluster
    float4 depth;               // x near depth, y far depth, z slice scale, w slice bias
    uint4 info;                 // x local light count, y 1 for linear slices, z reflection probe count,
                                // w decal count (low 16 bits) and decals per cluster (high 16)
};

[[vk::binding(BINDING_LIGHT_CLUSTER_PARAMS, 0)]] ConstantBuffer<LightClusterParams> u_light_clusters;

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
uint light_cluster_index(float3 viewPosition)
{
    float4 clip = mul(u_light_clusters.projection, float4(viewPosition, 1.0));
    uint3 grid = u_light_clusters.grid.xyz;
    uint x = light_cluster_tile(clip.x / clip.w, grid.x);
    uint y = light_cluster_tile(clip.y / clip.w, grid.y);
    uint slice = light_cluster_slice(-viewPosition.z);
    return x + grid.x * (y + grid.y * slice);
}

// Mirrors rendering_engine::max_reflection_probes_per_cluster.
static const uint AE_MAX_REFLECTION_PROBES_PER_CLUSTER = 8u;

// Where cluster's reflection probes start in light_cluster_indices: past
// every cluster's lights and decals, a block of
// AE_MAX_REFLECTION_PROBES_PER_CLUSTER + 1
// words per cluster, its probe count first, then the probes' indices in
// blend order (rendering_engine::light_cluster_probe_block).
uint light_cluster_probe_block(uint cluster)
{
    uint4 grid = u_light_clusters.grid;
    uint clusterCount = grid.x * grid.y * grid.z;
    uint decalCapacity = u_light_clusters.info.w >> 16;
    return clusterCount * (grid.w + decalCapacity) + cluster * (AE_MAX_REFLECTION_PROBES_PER_CLUSTER + 1u);
}

#ifndef LIGHT_CLUSTERS_WRITE
// The lists the light cluster pass wrote, read by the lit materials; its
// kernel defines LIGHT_CLUSTERS_WRITE and declares them writable itself.

// x offset into light_cluster_indices of the cluster's lights, y their
// count, z offset of its decals (include/decals.hlsli), w their count.
[[vk::binding(BINDING_LIGHT_CLUSTERS, 0)]] StructuredBuffer<uint4> light_clusters;

// Indices into the local lights (lights.hlsli), ascending within a
// cluster: its point lights first, then its spot lights; past every
// cluster's lights, indices into the decals, ascending within a cluster;
// past every cluster's decals, each cluster's reflection probes
// (light_cluster_probe_block).
[[vk::binding(BINDING_LIGHT_CLUSTER_INDICES, 0)]] StructuredBuffer<uint> light_cluster_indices;

// The cluster of the fragment at worldPosition: x the offset of its
// lights in light_cluster_indices, y their count.
uint2 light_cluster(float3 worldPosition)
{
    float3 viewPosition = mul(u_light_clusters.view, float4(worldPosition, 1.0)).xyz;
    return light_clusters[light_cluster_index(viewPosition)].xy;
}
#endif

#endif // AE_LIGHT_CLUSTERS_HLSLI
