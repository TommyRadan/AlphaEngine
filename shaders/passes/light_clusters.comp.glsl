// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#version 450

// Assigns the view's local lights to the clusters of its grid (see
// rendering_engine::light_cluster_pass): one invocation per cluster
// builds the cluster's view-space box and lists, in packed order, every
// light whose bounding sphere meets it, up to the per-cluster capacity
// (grid.w). An unbounded light (radius < 0) is listed by every cluster.
//
// A cluster's box is grown a little past its tile and slice: the edge
// tiles by one tile beyond the view and the first and last slices past
// the near and far planes, every box by a relative epsilon, so a
// fragment the projection jitter or rounding moves just outside its
// cluster's exact bounds is still inside its box.

#define LIGHT_CLUSTERS_WRITE
#include "include/bindings.glsl"
#include "include/light_clusters.glsl"

layout(local_size_x = 64) in;

// xyz world centre, w radius (< 0: unbounded), in packed light order.
layout(set = 0, binding = BINDING_LIGHT_CLUSTER_BOUNDS, std430) readonly buffer LightBounds
{
    vec4 light_bounds[];
};

// x offset into light_cluster_indices, y count.
layout(set = 0, binding = BINDING_LIGHT_CLUSTERS, std430) writeonly buffer LightClusters
{
    uvec2 light_clusters[];
};

layout(set = 0, binding = BINDING_LIGHT_CLUSTER_INDICES, std430) writeonly buffer LightClusterIndices
{
    uint light_cluster_indices[];
};

// The view-space point at view depth viewDepth on the ray through NDC
// point ndc: the ray is unprojected at NDC depth 0 and 1, which works for
// a perspective and an orthographic projection alike.
vec3 point_at_depth(vec2 ndc, float viewDepth)
{
    vec4 a = u_light_clusters.inverseProjection * vec4(ndc, 0.0, 1.0);
    vec4 b = u_light_clusters.inverseProjection * vec4(ndc, 1.0, 1.0);
    vec3 nearPoint = a.xyz / a.w;
    vec3 farPoint = b.xyz / b.w;
    float t = (viewDepth + nearPoint.z) / (nearPoint.z - farPoint.z);
    return mix(nearPoint, farPoint, t);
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

void main()
{
    uvec4 grid = u_light_clusters.grid;
    uint clusterCount = grid.x * grid.y * grid.z;
    uint cluster = gl_GlobalInvocationID.x;
    if (cluster >= clusterCount)
    {
        return;
    }
    uint x = cluster % grid.x;
    uint y = (cluster / grid.x) % grid.y;
    uint slice = cluster / (grid.x * grid.y);

    vec2 ndcMin = vec2(tile_edge(x, grid.x), tile_edge(y, grid.y));
    vec2 ndcMax = vec2(tile_edge(x + 1u, grid.x), tile_edge(y + 1u, grid.y));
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

    vec3 boxMin = vec3(1e30);
    vec3 boxMax = vec3(-1e30);
    for (int corner = 0; corner < 4; ++corner)
    {
        vec2 ndc = vec2((corner & 1) != 0 ? ndcMax.x : ndcMin.x, (corner & 2) != 0 ? ndcMax.y : ndcMin.y);
        vec3 n = point_at_depth(ndc, nearDepth);
        vec3 f = point_at_depth(ndc, farDepth);
        boxMin = min(boxMin, min(n, f));
        boxMax = max(boxMax, max(n, f));
    }
    float epsilon = 1e-4 * farDepth + 1e-5;
    boxMin -= vec3(epsilon);
    boxMax += vec3(epsilon);

    uint capacity = grid.w;
    uint offset = cluster * capacity;
    uint count = 0u;
    uint lightCount = u_light_clusters.info.x;
    for (uint i = 0u; i < lightCount && count < capacity; ++i)
    {
        vec4 bounds = light_bounds[i];
        bool reaches = bounds.w < 0.0;
        if (!reaches)
        {
            vec3 centre = (u_light_clusters.view * vec4(bounds.xyz, 1.0)).xyz;
            vec3 nearest = clamp(centre, boxMin, boxMax);
            vec3 offsetToBox = centre - nearest;
            reaches = dot(offsetToBox, offsetToBox) <= bounds.w * bounds.w;
        }
        if (reaches)
        {
            light_cluster_indices[offset + count] = i;
            ++count;
        }
    }
    light_clusters[cluster] = uvec2(offset, count);
}
