// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// The triangle normals of one geometry of the ray-tracing scene
// (rendering_engine/lighting/ray_tracing_scene.hpp), in object space: one
// invocation per triangle reads its three indices and their positions (the
// first three floats of each vertex record) and writes the unit normal of
// the triangle's plane at firstTriangle plus the triangle's index, the
// index a ray query's CommittedPrimitiveIndex() gives a hit on it. A
// degenerate triangle's normal is +z.

struct Params
{
    // Where the geometry's first vertex starts and the stride between
    // vertices, both in four-byte words.
    uint vertexOffset;
    uint vertexStride;
    uint firstIndex;
    uint triangleCount;
    uint firstTriangle;
    uint pad0;
    uint pad1;
    uint pad2;
};

[[vk::binding(0, 0)]] ConstantBuffer<Params> u_params;
[[vk::binding(1, 0)]] StructuredBuffer<uint> u_vertices;
[[vk::binding(2, 0)]] StructuredBuffer<uint> u_indices;
[[vk::binding(3, 0)]] RWStructuredBuffer<float4> u_normals;

float3 vertex_position(uint index)
{
    uint at = u_params.vertexOffset + index * u_params.vertexStride;
    return asfloat(uint3(u_vertices[at], u_vertices[at + 1u], u_vertices[at + 2u]));
}

[numthreads(64, 1, 1)] void cs_main(uint3 id : SV_DispatchThreadID)
{
    uint primitive = id.x;
    if (primitive >= u_params.triangleCount)
    {
        return;
    }
    uint first = u_params.firstIndex + primitive * 3u;
    float3 a = vertex_position(u_indices[first]);
    float3 b = vertex_position(u_indices[first + 1u]);
    float3 c = vertex_position(u_indices[first + 2u]);
    float3 across = cross(b - a, c - a);
    float length2 = dot(across, across);
    float3 normal = length2 > 1e-30 ? across * rsqrt(length2) : float3(0.0, 0.0, 1.0);
    u_normals[u_params.firstTriangle + primitive] = float4(normal, 0.0);
}
