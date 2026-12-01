// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#version 450

// Culls the instances of one instanced draw against the view frustum
// (rendering_engine/passes/instance_culling.hpp). One workgroup walks the
// draw's instance records 256 at a time: each invocation tests its
// instance's box (the geometry's bounds placed by the instance's model
// matrix) against the six planes, a scan over the workgroup numbers the
// survivors, and they are written, in their original order, after the ones
// earlier chunks kept. The kept count goes into the draw's indexed-indirect
// record, so the draw issues the survivors alone, in the order it would have
// drawn them.

#include "include/bindings.glsl"

layout(local_size_x = 256) in;

struct Instance
{
    mat4 model;
    vec4 color;
};

layout(set = 0, binding = BINDING_INSTANCE_CULL_PARAMS, std140) uniform Params
{
    // The view's frustum planes, a point p inside every one where
    // dot(plane.xyz, p) + plane.w >= 0.
    vec4 planes[6];
    // The geometry's object-space bounds.
    vec4 boundsMin;
    vec4 boundsMax;
    // x instances, y index count, z first index, w base vertex.
    uvec4 counts;
} u_params;

layout(set = 0, binding = BINDING_INSTANCE_CULL_SOURCE, std430) readonly buffer Source
{
    Instance instances[];
} u_source;

layout(set = 0, binding = BINDING_INSTANCE_CULL_KEPT, std430) writeonly buffer Kept
{
    Instance instances[];
} u_kept;

layout(set = 0, binding = BINDING_INSTANCE_CULL_ARGS, std430) writeonly buffer Args
{
    uint indexCount;
    uint instanceCount;
    uint firstIndex;
    int vertexOffset;
    uint firstInstance;
} u_args;

shared uint s_scan[256];

bool visible(mat4 model)
{
    // The box placed by the model matrix, as a centre and the half extents
    // of the box around it, which holds every corner.
    vec3 centre = (u_params.boundsMin.xyz + u_params.boundsMax.xyz) * 0.5;
    vec3 half_extent = (u_params.boundsMax.xyz - u_params.boundsMin.xyz) * 0.5;
    vec3 world_centre = (model * vec4(centre, 1.0)).xyz;
    vec3 world_half = abs(model[0].xyz) * half_extent.x + abs(model[1].xyz) * half_extent.y +
                      abs(model[2].xyz) * half_extent.z;
    for (int i = 0; i < 6; ++i)
    {
        vec4 plane = u_params.planes[i];
        if (dot(plane.xyz, world_centre) + dot(abs(plane.xyz), world_half) + plane.w < 0.0)
        {
            return false;
        }
    }
    return true;
}

void main()
{
    uint lane = gl_LocalInvocationIndex;
    uint count = u_params.counts.x;
    uint kept = 0u;
    for (uint start = 0u; start < count; start += 256u)
    {
        uint index = start + lane;
        bool keep = index < count && visible(u_source.instances[index].model);
        s_scan[lane] = keep ? 1u : 0u;
        barrier();
        // An inclusive scan over the workgroup (Hillis-Steele).
        for (uint offset = 1u; offset < 256u; offset <<= 1u)
        {
            uint value = lane >= offset ? s_scan[lane - offset] : 0u;
            barrier();
            s_scan[lane] += value;
            barrier();
        }
        if (keep)
        {
            u_kept.instances[kept + s_scan[lane] - 1u] = u_source.instances[index];
        }
        kept += s_scan[255];
        barrier();
    }
    if (lane == 0u)
    {
        u_args.indexCount = u_params.counts.y;
        u_args.instanceCount = kept;
        u_args.firstIndex = u_params.counts.z;
        u_args.vertexOffset = int(u_params.counts.w);
        u_args.firstInstance = 0u;
    }
}
