// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// Culls the instances of one instanced draw against the view frustum and
// past a distance of the camera
// (rendering_engine/passes/instance_culling.hpp). One workgroup walks the
// draw's instance records 256 at a time: each invocation tests its
// instance's box (the geometry's bounds placed by the instance's model
// matrix) against the six planes and, for a draw with a cull distance, the
// distance from the camera to its nearest point, a scan over the workgroup
// numbers the survivors, and they are written, in their original order,
// after the ones earlier chunks kept. The kept count goes into the draw's
// indexed-indirect record, so the draw issues the survivors alone, in the
// order it would have drawn them.

#include "include/bindings.hlsli"

struct Instance
{
    float4x4 model;
    float4 color;
};

struct Params
{
    // The view's frustum planes, a point p inside every one where
    // dot(plane.xyz, p) + plane.w >= 0.
    float4 planes[6];
    // The geometry's object-space bounds.
    float4 boundsMin;
    float4 boundsMax;
    // xyz the camera's world position, w the distance past which an
    // instance is culled, 0 for none.
    float4 camera;
    // x instances, y index count, z first index, w base vertex.
    uint4 counts;
};

// The draw's indexed-indirect record (VkDrawIndexedIndirectCommand), the
// one element of its buffer.
struct IndirectArgs
{
    uint indexCount;
    uint instanceCount;
    uint firstIndex;
    int vertexOffset;
    uint firstInstance;
};

[[vk::binding(BINDING_INSTANCE_CULL_PARAMS, 0)]] ConstantBuffer<Params> u_params;
[[vk::binding(BINDING_INSTANCE_CULL_SOURCE, 0)]] StructuredBuffer<Instance> u_source;
[[vk::binding(BINDING_INSTANCE_CULL_KEPT, 0)]] RWStructuredBuffer<Instance> u_kept;
[[vk::binding(BINDING_INSTANCE_CULL_ARGS, 0)]] RWStructuredBuffer<IndirectArgs> u_args;

groupshared uint s_scan[256];

bool visible(float4x4 model)
{
    // The box placed by the model matrix, as a centre and the half extents
    // of the box around it, which holds every corner. The rows of the
    // transpose are the matrix's columns, its basis vectors.
    float3 centre = (u_params.boundsMin.xyz + u_params.boundsMax.xyz) * 0.5;
    float3 half_extent = (u_params.boundsMax.xyz - u_params.boundsMin.xyz) * 0.5;
    float3 world_centre = mul(model, float4(centre, 1.0)).xyz;
    float4x4 columns = transpose(model);
    float3 world_half = abs(columns[0].xyz) * half_extent.x + abs(columns[1].xyz) * half_extent.y +
                        abs(columns[2].xyz) * half_extent.z;
    for (int i = 0; i < 6; ++i)
    {
        float4 plane = u_params.planes[i];
        if (dot(plane.xyz, world_centre) + dot(abs(plane.xyz), world_half) + plane.w < 0.0)
        {
            return false;
        }
    }
    float reach = u_params.camera.w;
    if (reach > 0.0)
    {
        // The camera's offset from the nearest point of the box.
        float3 outside = max(abs(u_params.camera.xyz - world_centre) - world_half, (float3)(0.0));
        if (dot(outside, outside) > reach * reach)
        {
            return false;
        }
    }
    return true;
}

[numthreads(256, 1, 1)]
void cs_main(uint lane : SV_GroupIndex)
{
    uint count = u_params.counts.x;
    uint kept = 0u;
    for (uint start = 0u; start < count; start += 256u)
    {
        uint index = start + lane;
        bool keep = index < count && visible(u_source[index].model);
        s_scan[lane] = keep ? 1u : 0u;
        GroupMemoryBarrierWithGroupSync();
        // An inclusive scan over the workgroup (Hillis-Steele).
        for (uint offset = 1u; offset < 256u; offset <<= 1u)
        {
            uint value = lane >= offset ? s_scan[lane - offset] : 0u;
            GroupMemoryBarrierWithGroupSync();
            s_scan[lane] += value;
            GroupMemoryBarrierWithGroupSync();
        }
        if (keep)
        {
            u_kept[kept + s_scan[lane] - 1u] = u_source[index];
        }
        kept += s_scan[255];
        GroupMemoryBarrierWithGroupSync();
    }
    if (lane == 0u)
    {
        IndirectArgs args;
        args.indexCount = u_params.counts.y;
        args.instanceCount = kept;
        args.firstIndex = u_params.counts.z;
        args.vertexOffset = int(u_params.counts.w);
        args.firstInstance = 0u;
        u_args[0] = args;
    }
}
