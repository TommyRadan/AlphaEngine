// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// Gathers the kept members of each batch of a pass's cull plan into the
// batch's indirect records, in member order, and writes how many there are
// (see rendering_engine::gpu_culling). One workgroup per batch walks its
// members a workgroup's width at a time, numbering the kept ones with a
// prefix sum in shared memory, so the records come out in the order the
// pass would have drawn them, whatever order the invocations run in. The
// records past the count are zeroed (no instances), so a device that issues
// every record up to the maximum draws nothing for them.

#include "include/gpu_cull.hlsli"

#define WIDTH 64

[[vk::binding(BINDING_CULL_MEMBERS, 0)]] StructuredBuffer<CullMember> members;
[[vk::binding(BINDING_CULL_BATCHES, 0)]] StructuredBuffer<CullBatch> batches;
[[vk::binding(BINDING_CULL_VERDICTS, 0)]] StructuredBuffer<uint> verdicts;
[[vk::binding(BINDING_CULL_RECORDS, 0)]] RWStructuredBuffer<IndirectRecord> records;
[[vk::binding(BINDING_CULL_COUNTS, 0)]] RWStructuredBuffer<uint> counts;

groupshared uint s_scan[WIDTH];

[numthreads(WIDTH, 1, 1)]
void cs_main(uint3 group_id : SV_GroupID, uint3 local_id : SV_GroupThreadID)
{
    // Batches past the dispatch's x limit continue along y, counts.z to a
    // row.
    uint batchIndex = group_id.x + group_id.y * u_cull.counts.z;
    if (batchIndex >= u_cull.counts.y)
    {
        return;
    }
    CullBatch batch = batches[batchIndex];
    uint lane = local_id.x;

    uint written = 0u;
    for (uint base = 0u; base < batch.memberCount; base += WIDTH)
    {
        uint slot = base + lane;
        uint kept = slot < batch.memberCount ? verdicts[batch.firstMember + slot] : 0u;
        s_scan[lane] = kept;
        GroupMemoryBarrierWithGroupSync();
        // Inclusive Hillis-Steele scan over the workgroup.
        for (uint stride = 1u; stride < WIDTH; stride <<= 1)
        {
            uint add = lane >= stride ? s_scan[lane - stride] : 0u;
            GroupMemoryBarrierWithGroupSync();
            s_scan[lane] += add;
            GroupMemoryBarrierWithGroupSync();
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
        GroupMemoryBarrierWithGroupSync();
    }

    for (uint rest = written + lane; rest < batch.memberCount; rest += WIDTH)
    {
        records[batch.firstRecord + rest] = (IndirectRecord)0;
    }
    if (lane == 0u)
    {
        counts[batchIndex] = written;
    }
}
