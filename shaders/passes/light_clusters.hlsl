// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// Assigns the view's local lights, reflection probes and decals to the
// clusters of its grid (see rendering_engine::light_cluster_pass): one
// invocation per cluster builds the cluster's view-space box and lists, in
// packed order, every light whose bounding sphere meets it, up to the
// per-cluster capacity (grid.w), every probe whose sphere meets it, and
// every decal whose box, bounded in view space, meets it, up to the
// decals' capacity (info.w's high 16 bits), past every cluster's lights in
// the same list. An unbounded light (radius < 0) is listed by every
// cluster.
//
// A cluster's box is grown a little past its tile and slice: the edge
// tiles by one tile beyond the view and the first and last slices past
// the near and far planes, every box by a relative epsilon, so a
// fragment the projection jitter or rounding moves just outside its
// cluster's exact bounds is still inside its box.

#define LIGHT_CLUSTERS_WRITE
#include "include/bindings.hlsli"
#include "include/light_clusters.hlsli"
#include "include/reflection_probes.hlsli"
#include "include/decals.hlsli"

// Mirrors rendering_engine::max_reflection_probes_per_cluster.
static const uint MAX_REFLECTION_PROBES_PER_CLUSTER = 8u;

// xyz world centre, w radius (< 0: unbounded), in packed light order.
[[vk::binding(BINDING_LIGHT_CLUSTER_BOUNDS, 0)]] StructuredBuffer<float4> light_bounds;

// x offset into light_cluster_indices of the cluster's lights, y their
// count, z offset of its decals, w their count.
[[vk::binding(BINDING_LIGHT_CLUSTERS, 0)]] RWStructuredBuffer<uint4> light_clusters;

[[vk::binding(BINDING_LIGHT_CLUSTER_INDICES, 0)]] RWStructuredBuffer<uint> light_cluster_indices;

// The view's ready reflection probes, in blend order, and each cluster's
// list of them: x offset into probe_cluster_indices, y count.
[[vk::binding(BINDING_REFLECTION_PROBES, 0)]] StructuredBuffer<ReflectionProbe> reflection_probes;
[[vk::binding(BINDING_REFLECTION_PROBE_CLUSTERS, 0)]] RWStructuredBuffer<uint2> probe_clusters;
[[vk::binding(BINDING_REFLECTION_PROBE_INDICES, 0)]] RWStructuredBuffer<uint> probe_cluster_indices;

// Whether the sphere around `bounds` (world centre xyz, radius w) meets the
// view-space box boxMin..boxMax.
bool sphere_meets_box(float4 bounds, float3 boxMin, float3 boxMax)
{
    float3 centre = mul(u_light_clusters.view, float4(bounds.xyz, 1.0)).xyz;
    float3 nearest = clamp(centre, boxMin, boxMax);
    float3 offsetToBox = centre - nearest;
    return dot(offsetToBox, offsetToBox) <= bounds.w * bounds.w;
}

// The view-space point at view depth viewDepth on the ray through NDC
// point ndc: the ray is unprojected at NDC depth 0 and 1, which works for
// a perspective and an orthographic projection alike.
float3 point_at_depth(float2 ndc, float viewDepth)
{
    float4 a = mul(u_light_clusters.inverseProjection, float4(ndc, 0.0, 1.0));
    float4 b = mul(u_light_clusters.inverseProjection, float4(ndc, 1.0, 1.0));
    float3 nearPoint = a.xyz / a.w;
    float3 farPoint = b.xyz / b.w;
    float t = (viewDepth + nearPoint.z) / (nearPoint.z - farPoint.z);
    return lerp(nearPoint, farPoint, t);
}

// The NDC coordinate where tile `tile` of `tiles` begins, the outer edges
// pushed one tile past the view.
float tile_edge(uint tile, uint tiles)
{
    float edge = float(tile) / float(tiles) * 2.0 - 1.0;
    if (tile == 0u)
    {
        edge -= 2.0 / float(tiles);
    }
    else if (tile == tiles)
    {
        edge += 2.0 / float(tiles);
    }
    return edge;
}

[numthreads(64, 1, 1)]
void cs_main(uint3 dispatch_id : SV_DispatchThreadID)
{
    uint4 grid = u_light_clusters.grid;
    uint clusterCount = grid.x * grid.y * grid.z;
    uint cluster = dispatch_id.x;
    if (cluster >= clusterCount)
    {
        return;
    }
    uint x = cluster % grid.x;
    uint y = (cluster / grid.x) % grid.y;
    uint slice = cluster / (grid.x * grid.y);

    float2 ndcMin = float2(tile_edge(x, grid.x), tile_edge(y, grid.y));
    float2 ndcMax = float2(tile_edge(x + 1u, grid.x), tile_edge(y + 1u, grid.y));
    float nearDepth = light_cluster_slice_depth(slice);
    float farDepth = light_cluster_slice_depth(slice + 1u);
    if (slice == 0u)
    {
        nearDepth = min(nearDepth, u_light_clusters.depth.x) * 0.5;
    }
    if (slice + 1u == grid.z)
    {
        farDepth = max(farDepth, u_light_clusters.depth.y) * 2.0;
    }

    float3 boxMin = (float3)1e30;
    float3 boxMax = (float3)-1e30;
    for (int corner = 0; corner < 4; ++corner)
    {
        float2 ndc = float2((corner & 1) != 0 ? ndcMax.x : ndcMin.x, (corner & 2) != 0 ? ndcMax.y : ndcMin.y);
        float3 n = point_at_depth(ndc, nearDepth);
        float3 f = point_at_depth(ndc, farDepth);
        boxMin = min(boxMin, min(n, f));
        boxMax = max(boxMax, max(n, f));
    }
    float epsilon = 1e-4 * farDepth + 1e-5;
    boxMin -= epsilon;
    boxMax += epsilon;

    uint capacity = grid.w;
    uint offset = cluster * capacity;
    uint count = 0u;
    uint lightCount = u_light_clusters.info.x;
    for (uint i = 0u; i < lightCount && count < capacity; ++i)
    {
        float4 bounds = light_bounds[i];
        bool reaches = bounds.w < 0.0;
        if (!reaches)
        {
            reaches = sphere_meets_box(bounds, boxMin, boxMax);
        }
        if (reaches)
        {
            light_cluster_indices[offset + count] = i;
            ++count;
        }
    }

    // The decals: each one's view-space bounds, its centre grown by its
    // half axes' absolute extents (rendering_engine::decal_view_bounds),
    // listed after every cluster's lights.
    uint decalTotal = u_light_clusters.info.w & 0xFFFFu;
    uint decalCapacity = u_light_clusters.info.w >> 16;
    uint decalOffset = clusterCount * capacity + cluster * decalCapacity;
    uint decalCount = 0u;
    for (uint d = 0u; d < decalTotal && decalCount < decalCapacity; ++d)
    {
        Decal decal = decals[d];
        float3 centre = mul(u_light_clusters.view, float4(decal.centre.xyz, 1.0)).xyz;
        float3 extent = abs(mul(u_light_clusters.view, float4(decal.axes[0].xyz, 0.0)).xyz) +
                        abs(mul(u_light_clusters.view, float4(decal.axes[1].xyz, 0.0)).xyz) +
                        abs(mul(u_light_clusters.view, float4(decal.axes[2].xyz, 0.0)).xyz);
        if (all(centre + extent >= boxMin) && all(centre - extent <= boxMax))
        {
            light_cluster_indices[decalOffset + decalCount] = d;
            ++decalCount;
        }
    }
    light_clusters[cluster] = uint4(offset, count, decalOffset, decalCount);

    uint probeOffset = cluster * MAX_REFLECTION_PROBES_PER_CLUSTER;
    uint probeCount = 0u;
    uint probes = u_light_clusters.info.z;
    for (uint p = 0u; p < probes && probeCount < MAX_REFLECTION_PROBES_PER_CLUSTER; ++p)
    {
        if (sphere_meets_box(reflection_probes[p].bounds, boxMin, boxMax))
        {
            probe_cluster_indices[probeOffset + probeCount] = p;
            ++probeCount;
        }
    }
    probe_clusters[cluster] = uint2(probeOffset, probeCount);
}
