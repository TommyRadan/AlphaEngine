// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// Tests every member of a pass's cull plan against its view (see
// rendering_engine::gpu_culling) and writes its verdict for the cluster
// test (gpu_cull_clusters.hlsl): CULL_KEEP to draw it, CULL_VISIBLE when it
// passed this phase's tests, CULL_DRAWN_BEFORE in a second phase when the
// first drew it.
//
// The frustum test is the CPU's (core::math::frustum::intersects). A
// two-phase view (the scene's occlusion culling) also reads the history,
// one word per draw record, set when the draw was visible the frame before:
// the first phase keeps the visible draws that were visible then, the
// second the visible draws that were not and that the depth pyramid,
// reduced from the depth the first phase laid down, does not hide, and
// records who is visible now for the next frame (include/gpu_cull.hlsli has
// the occlusion test).

#include "include/gpu_cull.hlsli"

[[vk::binding(BINDING_CULL_MEMBERS, 0)]] StructuredBuffer<CullMember> members;
[[vk::binding(BINDING_CULL_VERDICTS, 0)]] RWStructuredBuffer<uint> verdicts;
[[vk::binding(BINDING_CULL_HISTORY, 0)]] RWStructuredBuffer<uint> history;

[numthreads(64, 1, 1)]
void cs_main(uint3 dispatch_id : SV_DispatchThreadID)
{
    uint index = dispatch_id.x;
    if (index >= u_cull.counts.x)
    {
        return;
    }

    CullMember member = members[index];
    CullView view = load_cull_view(asuint(member.boundsMin.w));
    bool visible = cull_in_frustum(view, member.boundsMin.xyz, member.boundsMax.xyz);
    bool keep = visible;
    bool drawnBefore = false;
    uint phase = view.flags.x;
    if (phase == 1u)
    {
        keep = keep && history[member.drawIndex] != 0u;
    }
    else if (phase == 2u)
    {
        visible = visible && (view.flags.y == 0u ||
                              !cull_occluded(view.viewProjection, member.boundsMin.xyz, member.boundsMax.xyz));
        drawnBefore = history[member.drawIndex] != 0u;
        history[member.drawIndex] = visible ? 1u : 0u;
        keep = visible && !drawnBefore;
    }
    verdicts[index] = (keep ? CULL_KEEP : 0u) | (visible ? CULL_VISIBLE : 0u) | (drawnBefore ? CULL_DRAWN_BEFORE : 0u);
}
