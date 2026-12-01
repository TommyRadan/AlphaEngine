// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#version 450

// Gathers the kept members of each batch of a pass's cull plan into the
// batch's indirect records, in member order, and writes how many there are
// (see rendering_engine::gpu_culling). One workgroup per batch walks its
// members a workgroup's width at a time, numbering the kept ones with a
// prefix sum in shared memory, so the records come out in the order the
// pass would have drawn them, whatever order the invocations run in. The
// records past the count are zeroed (no instances), so a device that issues
// every record up to the maximum draws nothing for them.

#include "include/gpu_cull.glsl"

#define WIDTH 64

layout(local_size_x = WIDTH) in;

layout(set = 0, binding = BINDING_CULL_MEMBERS, std430) readonly buffer CullMembers
{
    CullMember members[];
};

layout(set = 0, binding = BINDING_CULL_BATCHES, std430) readonly buffer CullBatches
{
    CullBatch batches[];
};

layout(set = 0, binding = BINDING_CULL_VERDICTS, std430) readonly buffer CullVerdicts
{
    uint verdicts[];
};

layout(set = 0, binding = BINDING_CULL_RECORDS, std430) writeonly buffer CullRecords
{
    IndirectRecord records[];
};

layout(set = 0, binding = BINDING_CULL_COUNTS, std430) writeonly buffer CullCounts
{
    uint counts[];
};

shared uint s_scan[WIDTH];

void main()
{
    // Batches past the dispatch's x limit continue along y.
    uint batchIndex = gl_WorkGroupID.x + gl_WorkGroupID.y * gl_NumWorkGroups.x;
    if (batchIndex >= u_cull.counts.y)
    {
        return;
    }
    CullBatch batch = batches[batchIndex];
    uint lane = gl_LocalInvocationID.x;

    uint written = 0u;
    for (uint base = 0u; base < batch.memberCount; base += WIDTH)
    {
        uint slot = base + lane;
        uint kept = slot < batch.memberCount ? verdicts[batch.firstMember + slot] : 0u;
        s_scan[lane] = kept;
        barrier();
        // Inclusive Hillis-Steele scan over the workgroup.
        for (uint step = 1u; step < WIDTH; step <<= 1)
        {
            uint add = lane >= step ? s_scan[lane - step] : 0u;
            barrier();
            s_scan[lane] += add;
            barrier();
        }
        uint position = written + s_scan[lane] - kept;
        uint total = s_scan[WIDTH - 1u];
        if (kept != 0u)
        {
            CullMember member = members[batch.firstMember + slot];
            IndirectRecord record;
            record.indexCount = member.indexCount;
            record.instanceCount = 1u;
            record.firstIndex = member.firstIndex;
            record.vertexOffset = member.baseVertex;
            record.firstInstance = member.drawIndex;
            records[batch.firstRecord + position] = record;
        }
        written += total;
        // Every lane has read the scan before the next chunk overwrites it.
        barrier();
    }

    for (uint slot = written + lane; slot < batch.memberCount; slot += WIDTH)
    {
        records[batch.firstRecord + slot] = IndirectRecord(0u, 0u, 0u, 0, 0u);
    }
    if (lane == 0u)
    {
        counts[batchIndex] = written;
    }
}
