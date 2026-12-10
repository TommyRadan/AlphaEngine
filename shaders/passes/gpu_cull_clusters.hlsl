// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// Turns each member's verdict (gpu_cull.hlsl) into the verdicts of its
// record slots, which follow the members' in the verdicts buffer (see
// rendering_engine::gpu_culling): one workgroup per member, a slot per
// cluster of a member with clusters, one slot for any other. A slot's
// verdict is the member's index plus one when its record is drawn, else 0.
//
// A member without clusters keeps its slot when the member is kept. A
// member with clusters tests each of them while the member passed: its box,
// placed by the member's world matrix, against the view's frustum, its
// backface cone against the view's eye (when the member's flags and the view
// allow it), and its box against the depth pyramid when the dispatch tests
// one. In a first phase that pyramid is the previous frame's, tested through
// that frame's view-projection, so a cluster hidden then is left for the
// second phase, which tests every cluster of every visible member against
// the pyramid of this frame's first phase and draws those the first phase
// did not: a cluster the first phase drew keeps its slot's verdict from
// then, which tells the second phase not to draw it again.

#include "include/gpu_cull.hlsli"

#define WIDTH 64

[[vk::binding(BINDING_CULL_MEMBERS, 0)]] StructuredBuffer<CullMember> members;
[[vk::binding(BINDING_CULL_VERDICTS, 0)]] RWStructuredBuffer<uint> verdicts;
[[vk::binding(BINDING_CULL_CLUSTERS, 0)]] StructuredBuffer<CullCluster> clusters;

float3 cull_transform_point(CullMember member, float3 position)
{
    float4 p = float4(position, 1.0);
    return float3(dot(member.worldRows[0], p), dot(member.worldRows[1], p), dot(member.worldRows[2], p));
}

float3 cull_transform_vector(CullMember member, float3 direction)
{
    return float3(dot(member.worldRows[0].xyz, direction),
                  dot(member.worldRows[1].xyz, direction),
                  dot(member.worldRows[2].xyz, direction));
}

// The world box around an object-space box (Arvo's method).
void cull_world_box(CullMember member, float3 boxMin, float3 boxMax, out float3 worldMin, out float3 worldMax)
{
    float3 center = cull_transform_point(member, (boxMin + boxMax) * 0.5);
    float3 halfExtent = (boxMax - boxMin) * 0.5;
    float3 extent = float3(dot(abs(member.worldRows[0].xyz), halfExtent),
                           dot(abs(member.worldRows[1].xyz), halfExtent),
                           dot(abs(member.worldRows[2].xyz), halfExtent));
    worldMin = center - extent;
    worldMax = center + extent;
}

// Whether every triangle of the cluster faces away from the view.
bool cull_backfacing(CullView view, CullMember member, CullCluster cluster)
{
    uint mode = (uint)view.eye.w;
    float cutoff = cluster.coneApex.w;
    if (mode == 0u || (member.clusterFlags & 1u) == 0u || cutoff >= 1.0)
    {
        return false;
    }
    float3 axis = cull_transform_vector(member, cluster.coneAxis.xyz);
    float axisLength = length(axis);
    if (axisLength <= 1.0e-8)
    {
        return false;
    }
    axis /= axisLength;
    float3 toApex;
    if (mode == 1u)
    {
        toApex = cull_transform_point(member, cluster.coneApex.xyz) - view.eye.xyz;
        float distance = length(toApex);
        if (distance <= 1.0e-6)
        {
            return false;
        }
        toApex /= distance;
    }
    else
    {
        toApex = view.eye.xyz;
    }
    return dot(toApex, axis) >= cutoff;
}

// The level selection's CPU twins are in passes/cluster_lod.hpp.
//
// The pixels @p error, measured in @p sphere (object space), covers on
// screen at most: the error and the sphere placed by the member's world
// matrix and seen from the sphere's nearest point to the eye. A negative
// scale is an orthographic view's, the same at any distance.
float cull_projected_error(CullView view, CullMember member, float4 sphere, float error)
{
    float scale = asfloat(view.flags.z);
    if (error >= 3.0e38)
    {
        return 3.0e38;
    }
    float worldError = error * member.errorScale;
    if (scale < 0.0)
    {
        return worldError * -scale;
    }
    float3 center = cull_transform_point(member, sphere.xyz);
    float distance = length(center - view.eye.xyz) - sphere.w * member.errorScale;
    return worldError * scale / max(distance, 1.0e-4);
}

// Which of a cluster's groups the GPU holds: whether its own is resident,
// and whether the finer group it stands for is absent, so that it is drawn
// in that group's place. The cluster's record carries both as flags in
// errors.z (rendering_engine::cluster_absent and cluster_source_absent),
// which the cluster page streamer sets as pages arrive and leave; a mesh
// whose hierarchy is held whole keeps them 0.
struct ClusterResidency
{
    bool present;
    bool sourceAbsent;
};

ClusterResidency cull_cluster_residency(CullMember member, uint cluster)
{
    uint flags = asuint(clusters[member.firstCluster + cluster].errors.z);
    ClusterResidency residency;
    residency.present = (flags & 1u) == 0u;
    residency.sourceAbsent = (flags & 2u) != 0u;
    return residency;
}

// The cut rule over projected errors (cluster_cut_selected's twin): a
// resident cluster whose parent's error covers more than the threshold, and
// whose own covers at most the threshold or whose finer group is absent.
bool cull_cut_rule(float ownError, float parentError, float threshold, ClusterResidency residency)
{
    return residency.present && parentError > threshold && (ownError <= threshold || residency.sourceAbsent);
}

// Whether the cluster is the level drawn for the view. Without a scale the
// rule runs on the raw errors against 0, which keeps the finest level (an
// error of 0, under a coarser parent's).
bool cull_selected_level(CullView view, CullMember member, CullCluster cluster, uint clusterIndex)
{
    ClusterResidency residency = cull_cluster_residency(member, clusterIndex);
    if (asfloat(view.flags.z) == 0.0)
    {
        return cull_cut_rule(cluster.errors.x, cluster.errors.y, 0.0, residency);
    }
    return cull_cut_rule(cull_projected_error(view, member, cluster.lodSphere, cluster.errors.x),
                         cull_projected_error(view, member, cluster.parentSphere, cluster.errors.y),
                         asfloat(view.flags.w),
                         residency);
}

[numthreads(WIDTH, 1, 1)]
void cs_main(uint3 group_id : SV_GroupID, uint3 local_id : SV_GroupThreadID)
{
    // Members past the dispatch's x limit continue along y, counts.z to a
    // row.
    uint memberIndex = group_id.x + group_id.y * u_cull.counts.z;
    if (memberIndex >= u_cull.counts.x)
    {
        return;
    }
    CullMember member = members[memberIndex];
    uint verdict = verdicts[memberIndex];
    uint firstSlot = u_cull.counts.x + asuint(member.boundsMax.w);
    uint lane = local_id.x;
    uint drawn = memberIndex + 1u;

    if (member.clusterCount == 0u)
    {
        if (lane == 0u)
        {
            verdicts[firstSlot] = (verdict & CULL_KEEP) != 0u ? drawn : 0u;
        }
        return;
    }

    CullView view = load_cull_view(asuint(member.boundsMin.w));
    uint phase = view.flags.x;
    bool testPyramid = view.flags.y != 0u;
    float4x4 pyramidViewProjection = phase == 1u ? cull_previous_view_projection() : view.viewProjection;
    // A first phase tests the members drawn the frame before, a second the
    // members visible now, single phases the members kept.
    bool live = phase == 2u ? (verdict & CULL_VISIBLE) != 0u : (verdict & CULL_KEEP) != 0u;
    bool drawnBefore = (verdict & CULL_DRAWN_BEFORE) != 0u;

    for (uint local = lane; local < member.clusterCount; local += WIDTH)
    {
        uint slot = firstSlot + local;
        bool keep = false;
        if (live)
        {
            CullCluster cluster = clusters[member.firstCluster + local];
            float3 worldMin;
            float3 worldMax;
            cull_world_box(member, cluster.boundsMin.xyz, cluster.boundsMax.xyz, worldMin, worldMax);
            keep = cull_selected_level(view, member, cluster, local) && cull_in_frustum(view, worldMin, worldMax) &&
                   !cull_backfacing(view, member, cluster);
            if (keep && testPyramid)
            {
                keep = !cull_occluded(pyramidViewProjection, worldMin, worldMax);
            }
            if (keep && phase == 2u && drawnBefore)
            {
                // The first phase drew it already.
                keep = verdicts[slot] == 0u;
            }
        }
        verdicts[slot] = keep ? drawn : 0u;
    }
}
