// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#version 450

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

#include "include/gpu_cull.glsl"

layout(local_size_x = 64) in;

layout(set = 0, binding = BINDING_CULL_MEMBERS, std430) readonly buffer CullMembers
{
    CullMember members[];
};

layout(set = 0, binding = BINDING_CULL_VERDICTS, std430) writeonly buffer CullVerdicts
{
    uint verdicts[];
};

layout(set = 0, binding = BINDING_CULL_HISTORY, std430) buffer CullHistory
{
    uint history[];
};

layout(set = 0, binding = BINDING_CULL_DEPTH_PYRAMID) uniform texture2D depthPyramidTexture;
layout(set = 0, binding = BINDING_CULL_DEPTH_PYRAMID + BINDING_SAMPLER_OFFSET) uniform sampler depthPyramidSampler;

bool in_frustum(CullView view, vec3 boxMin, vec3 boxMax)
{
    for (int i = 0; i < 6; ++i)
    {
        vec4 plane = view.planes[i];
        vec3 positive = vec3(plane.x >= 0.0 ? boxMax.x : boxMin.x,
                             plane.y >= 0.0 ? boxMax.y : boxMin.y,
                             plane.z >= 0.0 ? boxMax.z : boxMin.z);
        if (dot(plane.xyz, positive) + plane.w < 0.0)
        {
            return false;
        }
    }
    return true;
}

float pyramid_depth(ivec2 texel, int level)
{
    return texelFetch(sampler2D(depthPyramidTexture, depthPyramidSampler), texel, level).r;
}

bool occluded(CullView view, vec3 boxMin, vec3 boxMax)
{
    uint levels = u_cull.pyramid.x;
    if (levels == 0u)
    {
        return false;
    }

    vec2 lowest = vec2(1.0e30);
    vec2 highest = vec2(-1.0e30);
    float nearest = 1.0;
    for (int corner = 0; corner < 8; ++corner)
    {
        vec3 point = vec3((corner & 1) != 0 ? boxMax.x : boxMin.x,
                          (corner & 2) != 0 ? boxMax.y : boxMin.y,
                          (corner & 4) != 0 ? boxMax.z : boxMin.z);
        vec4 clip = view.viewProjection * vec4(point, 1.0);
        if (clip.w <= 1.0e-5)
        {
            return false;
        }
        vec3 ndc = clip.xyz / clip.w;
        // y-up NDC to a top-left texture origin (include/coordinates.glsl).
        vec2 uv = vec2(ndc.x * 0.5 + 0.5, 0.5 - ndc.y * 0.5);
        lowest = min(lowest, uv);
        highest = max(highest, uv);
        nearest = min(nearest, ndc.z);
    }
    if (nearest <= 0.0)
    {
        return false;
    }

    vec2 size = vec2(u_cull.pyramid.zw);
    vec2 first = clamp(lowest * size - 1.0, vec2(0.0), size - 1.0);
    vec2 last = clamp(highest * size + 1.0, vec2(0.0), size - 1.0);
    vec2 extent = last - first;

    // The level at which the rectangle spans no more than two texels a
    // side, so its four corner texels cover all of it.
    int level = int(ceil(log2(max(max(extent.x, extent.y), 1.0))));
    level = clamp(level, 0, int(levels) - 1);
    ivec2 levelSize = max(ivec2(u_cull.pyramid.zw) >> level, ivec2(1));
    ivec2 a = min(ivec2(first) >> level, levelSize - 1);
    ivec2 b = min(ivec2(last) >> level, levelSize - 1);
    float farthest = max(max(pyramid_depth(a, level), pyramid_depth(ivec2(b.x, a.y), level)),
                         max(pyramid_depth(ivec2(a.x, b.y), level), pyramid_depth(b, level)));
    // A margin above the depth buffer's precision keeps a box that touches
    // its occluder drawn.
    return nearest > farthest + 1.0e-5;
}

void main()
{
    uint index = gl_GlobalInvocationID.x;
    if (index >= u_cull.counts.x)
    {
        return;
    }
    CullMember member = members[index];
    CullView view = u_cull.views[floatBitsToUint(member.boundsMin.w)];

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
