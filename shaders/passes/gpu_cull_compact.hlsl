// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// Gathers the kept record slots of each batch of a pass's cull plan into the
// batch's indirect records, in slot order, and writes how many there are
// and how many triangles they draw (see rendering_engine::gpu_culling). One
// workgroup per batch walks its slots a workgroup's width at a time,
// numbering the kept ones with a prefix sum in shared memory, so the records
// come out in the order the pass would have drawn them, whatever order the
// invocations run in. A slot's verdict (gpu_cull_clusters.hlsl) names its
// member, and a slot of a member with clusters draws the cluster at its
// place among the member's. The records past the count are zeroed (no
// instances), so a device that issues every record up to the maximum draws
// nothing for them. Beside each record it writes the kept slot as a mesh
// task, the member and the cluster among the member's, and the batch's
// mesh-task launch, which a mesh pipeline draws the batch's kept clusters
// with (include/lit_vertex.hlsli): a workgroup per task, in rows of
// MESH_LAUNCH_ROW, the task count in w. On a device that honours no first
// instance (CullBatch::fixedSlots) each record stays at its slot instead,
// with firstInstance 0, and a dropped slot's record is empty.

#include "include/gpu_cull.hlsli"

#define WIDTH 64

[[vk::binding(BINDING_CULL_MEMBERS, 0)]] StructuredBuffer<CullMember> members;
[[vk::binding(BINDING_CULL_BATCHES, 0)]] StructuredBuffer<CullBatch> batches;
[[vk::binding(BINDING_CULL_VERDICTS, 0)]] StructuredBuffer<uint> verdicts;
[[vk::binding(BINDING_CULL_RECORDS, 0)]] RWStructuredBuffer<IndirectRecord> records;
[[vk::binding(BINDING_CULL_COUNTS, 0)]] RWStructuredBuffer<uint> counts;
[[vk::binding(BINDING_CULL_CLUSTERS, 0)]] StructuredBuffer<CullCluster> clusters;
[[vk::binding(BINDING_CULL_TASKS, 0)]] RWStructuredBuffer<uint2> tasks;
[[vk::binding(BINDING_CULL_MESH_LAUNCHES, 0)]] RWStructuredBuffer<uint4> launches;

// The most mesh workgroups a launch has along x: the least every device
// with mesh shaders supports.
#define MESH_LAUNCH_ROW 65535u

groupshared uint s_scan[WIDTH];
groupshared uint s_triangles;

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
    if (lane == 0u)
    {
        s_triangles = 0u;
    }
    GroupMemoryBarrierWithGroupSync();

    uint written = 0u;
    for (uint base = 0u; base < batch.recordCount; base += WIDTH)
    {
        uint slot = base + lane;
        uint verdict = slot < batch.recordCount ? verdicts[u_cull.counts.x + batch.firstRecord + slot] : 0u;
        uint kept = verdict != 0u ? 1u : 0u;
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
        uint position = batch.fixedSlots != 0u ? slot : written + s_scan[lane] - kept;
        uint total = s_scan[WIDTH - 1u];
        if (kept == 0u && batch.fixedSlots != 0u && slot < batch.recordCount)
        {
            records[batch.firstRecord + slot] = (IndirectRecord)0;
        }
        if (kept != 0u)
        {
            CullMember member = members[verdict - 1u];
            IndirectRecord record;
            record.indexCount = member.indexCount;
            record.firstIndex = member.firstIndex;
            uint local = 0u;
            if (member.clusterCount != 0u)
            {
                local = batch.firstRecord + slot - asuint(member.boundsMax.w);
                CullCluster cluster = clusters[member.firstCluster + local];
                record.indexCount = asuint(cluster.boundsMax.w);
                record.firstIndex = member.firstIndex + asuint(cluster.boundsMin.w);
            }
            record.instanceCount = 1u;
            record.vertexOffset = member.baseVertex;
            record.firstInstance = batch.fixedSlots != 0u ? 0u : member.drawIndex;
            records[batch.firstRecord + position] = record;
            tasks[batch.firstRecord + position] = uint2(verdict - 1u, local);
            InterlockedAdd(s_triangles, record.indexCount / 3u);
        }
        written += total;
        // Every lane has read the scan before the next chunk overwrites it.
        GroupMemoryBarrierWithGroupSync();
    }

    for (uint rest = written + lane; batch.fixedSlots == 0u && rest < batch.recordCount; rest += WIDTH)
    {
        records[batch.firstRecord + rest] = (IndirectRecord)0;
    }
    if (lane == 0u)
    {
        uint rows = (written + MESH_LAUNCH_ROW - 1u) / MESH_LAUNCH_ROW;
        launches[batchIndex] = uint4(min(written, MESH_LAUNCH_ROW), rows, rows != 0u ? 1u : 0u, written);
        counts[batchIndex] = written;
        // The triangle counts follow the record counts, one per batch.
        counts[u_cull.counts.y + batchIndex] = s_triangles;
    }
}
