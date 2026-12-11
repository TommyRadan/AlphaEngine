// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// The triangle normals of one geometry of the ray-tracing scene
// (rendering_engine/lighting/ray_tracing_scene.hpp), in object space: one
// invocation per triangle reads its three indices and their positions (the
// first three floats of each vertex record) and writes the unit normal of
// the triangle's plane at firstTriangle plus the triangle's index, the
// index a ray query's CommittedPrimitiveIndex() gives a hit on it. A
// degenerate triangle's normal is +z.
//
// With RAY_TRACING_TEXCOORDS it also writes, four float4s per triangle at
// the same index, its corners' texture coordinates and the tangent and
// bitangent they span in object space, as
// rendering_engine::path_tracing_texcoord holds them
// (rendering_engine/lighting/path_tracing_scene.hpp, whose
// path_tracing_tangent_frame computes the same); a geometry whose records
// keep no texture coordinates (uvOffset 0) writes zeros.

struct Params
{
    // Where the geometry's first vertex starts and the stride between
    // vertices, both in four-byte words.
    uint vertexOffset;
    uint vertexStride;
    uint firstIndex;
    uint triangleCount;
    uint firstTriangle;
    // Where a vertex record keeps its texture coordinates, in four-byte
    // words from its start; 0 where it keeps none.
    uint uvOffset;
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

#ifdef RAY_TRACING_TEXCOORDS
[[vk::binding(4, 0)]] RWStructuredBuffer<float4> u_texcoords;

float2 vertex_uv(uint index)
{
    uint at = u_params.vertexOffset + index * u_params.vertexStride + u_params.uvOffset;
    return asfloat(uint2(u_vertices[at], u_vertices[at + 1u]));
}

// The record of the triangle at @p slot over the corners @p corners at
// @p a, @p b and @p c.
void write_texcoords(uint slot, uint3 corners, float3 a, float3 b, float3 c)
{
    float4 uvAB = float4(0.0, 0.0, 0.0, 0.0);
    float4 uvC = float4(0.0, 0.0, 0.0, 0.0);
    float3 tangent = float3(0.0, 0.0, 0.0);
    float3 bitangent = float3(0.0, 0.0, 0.0);
    if (u_params.uvOffset != 0u)
    {
        float2 ua = vertex_uv(corners.x);
        float2 ub = vertex_uv(corners.y);
        float2 uc = vertex_uv(corners.z);
        uvAB = float4(ua, ub);
        uvC = float4(uc, 0.0, 0.0);
        float2 d1 = ub - ua;
        float2 d2 = uc - ua;
        float determinant = d1.x * d2.y - d2.x * d1.y;
        if (abs(determinant) > 1e-12)
        {
            float inverse = 1.0 / determinant;
            float3 edge1 = b - a;
            float3 edge2 = c - a;
            tangent = (edge1 * d2.y - edge2 * d1.y) * inverse;
            bitangent = (edge2 * d1.x - edge1 * d2.x) * inverse;
        }
    }
    uint at = slot * 4u;
    u_texcoords[at] = uvAB;
    u_texcoords[at + 1u] = uvC;
    u_texcoords[at + 2u] = float4(tangent, 0.0);
    u_texcoords[at + 3u] = float4(bitangent, 0.0);
}
#endif

[numthreads(64, 1, 1)] void cs_main(uint3 id : SV_DispatchThreadID)
{
    uint primitive = id.x;
    if (primitive >= u_params.triangleCount)
    {
        return;
    }
    uint first = u_params.firstIndex + primitive * 3u;
    uint3 corners = uint3(u_indices[first], u_indices[first + 1u], u_indices[first + 2u]);
    float3 a = vertex_position(corners.x);
    float3 b = vertex_position(corners.y);
    float3 c = vertex_position(corners.z);
    float3 across = cross(b - a, c - a);
    float length2 = dot(across, across);
    float3 normal = length2 > 1e-30 ? across * rsqrt(length2) : float3(0.0, 0.0, 1.0);
    u_normals[u_params.firstTriangle + primitive] = float4(normal, 0.0);
#ifdef RAY_TRACING_TEXCOORDS
    write_texcoords(u_params.firstTriangle + primitive, corners, a, b, c);
#endif
}
