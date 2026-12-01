// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// Tests every member of a pass's cull plan against its view (see
// rendering_engine::gpu_culling) and writes its verdict, 1 to draw it and 0
// to cull it, for the compaction to gather.
//
// The frustum test is the CPU's (core::math::frustum::intersects): a box is
// culled when it lies wholly behind one of the six planes. A two-phase view
// (the scene's occlusion culling) also reads the history, one word per draw
// record, set when the draw was visible the frame before: the first phase
// keeps the visible draws that were visible then, the second the visible
// draws that were not and that the depth pyramid, reduced from the depth
// the first phase laid down, does not hide, and records who is visible now
// for the next frame.
//
// The occlusion test is conservative: the box's eight corners are projected
// through the view-projection the pass rasterises with, and the box is
// hidden only when its nearest depth lies past the farthest depth the
// pyramid holds anywhere under its screen rectangle, grown by a pixel. A
// box that reaches the camera plane or the near plane is never hidden.

#include "include/coordinates.hlsli"
#include "include/gpu_cull.hlsli"

[[vk::binding(BINDING_CULL_MEMBERS, 0)]] StructuredBuffer<CullMember> members;
[[vk::binding(BINDING_CULL_VERDICTS, 0)]] RWStructuredBuffer<uint> verdicts;
[[vk::binding(BINDING_CULL_HISTORY, 0)]] RWStructuredBuffer<uint> history;
[[vk::binding(BINDING_CULL_DEPTH_PYRAMID, 0)]] Texture2D depthPyramidTexture;
[[vk::binding(BINDING_CULL_DEPTH_PYRAMID + BINDING_SAMPLER_OFFSET, 0)]] SamplerState depthPyramidSampler;

bool in_frustum(CullView view, float3 boxMin, float3 boxMax)
{
    for (int i = 0; i < 6; ++i)
    {
        float4 plane = view.planes[i];
        float3 positive = float3(plane.x >= 0.0 ? boxMax.x : boxMin.x,
                                 plane.y >= 0.0 ? boxMax.y : boxMin.y,
                                 plane.z >= 0.0 ? boxMax.z : boxMin.z);
        if (dot(plane.xyz, positive) + plane.w < 0.0)
        {
            return false;
        }
    }
    return true;
}

float pyramid_depth(int2 texel, int level)
{
    return depthPyramidTexture.Load(int3(texel, level)).r;
}

bool occluded(CullView view, float3 boxMin, float3 boxMax)
{
    uint levels = u_cull.pyramid.x;
    if (levels == 0u)
    {
        return false;
    }

    float2 lowest = (float2)1.0e30;
    float2 highest = (float2)-1.0e30;
    float nearest = 1.0;
    for (int corner = 0; corner < 8; ++corner)
    {
        float3 position = float3((corner & 1) != 0 ? boxMax.x : boxMin.x,
                                 (corner & 2) != 0 ? boxMax.y : boxMin.y,
                                 (corner & 4) != 0 ? boxMax.z : boxMin.z);
        float4 clip = mul(view.viewProjection, float4(position, 1.0));
        if (clip.w <= 1.0e-5)
        {
            return false;
        }
        float3 ndc = clip.xyz / clip.w;
        // y-up NDC to a top-left texture origin (include/coordinates.hlsli).
        float2 uv = ndc_to_uv(ndc.xy);
        lowest = min(lowest, uv);
        highest = max(highest, uv);
        nearest = min(nearest, ndc.z);
    }
    if (nearest <= 0.0)
    {
        return false;
    }

    float2 size = float2(u_cull.pyramid.zw);
    float2 first = clamp(lowest * size - 1.0, (float2)0.0, size - 1.0);
    float2 last = clamp(highest * size + 1.0, (float2)0.0, size - 1.0);
    float2 extent = last - first;

    // The level at which the rectangle spans no more than two texels a
    // side, so its four corner texels cover all of it.
    int level = int(ceil(log2(max(max(extent.x, extent.y), 1.0))));
    level = clamp(level, 0, int(levels) - 1);
    int2 levelSize = max(int2(u_cull.pyramid.zw) >> level, (int2)1);
    int2 a = min(int2(first) >> level, levelSize - 1);
    int2 b = min(int2(last) >> level, levelSize - 1);
    float farthest = max(max(pyramid_depth(a, level), pyramid_depth(int2(b.x, a.y), level)),
                         max(pyramid_depth(int2(a.x, b.y), level), pyramid_depth(b, level)));
    // A margin above the depth buffer's precision keeps a box that touches
    // its occluder drawn.
    return nearest > farthest + 1.0e-5;
}

[numthreads(64, 1, 1)]
void cs_main(uint3 dispatch_id : SV_DispatchThreadID)
{
    uint index = dispatch_id.x;
    if (index >= u_cull.counts.x)
    {
        return;
    }
    CullMember member = members[index];
    CullView view = u_cull.views[asuint(member.boundsMin.w)];

    bool keep = in_frustum(view, member.boundsMin.xyz, member.boundsMax.xyz);
    uint phase = view.flags.x;
    if (phase == 1u)
    {
        keep = keep && history[member.drawIndex] != 0u;
    }
    else if (phase == 2u)
    {
        bool visible = keep && (view.flags.y == 0u || !occluded(view, member.boundsMin.xyz, member.boundsMax.xyz));
        bool drawn = history[member.drawIndex] != 0u;
        history[member.drawIndex] = visible ? 1u : 0u;
        keep = visible && !drawn;
    }
    verdicts[index] = keep ? 1u : 0u;
}
