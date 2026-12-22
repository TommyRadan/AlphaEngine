// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// The screen-space reflections' trace and the weights of a hit
// (rendering_engine/passes/screen_space_reflections.hpp, whose comment has
// the method), and the ScreenSpaceReflectionParams record, mirroring
// rendering_engine::gpu_screen_space_reflection_params. Every function
// matches its C++ twin. The history the trace walks is the caller's: a
// Texture2D whose alpha holds, at every level, the nearest view depth
// beneath each texel.
#ifndef AE_SCREEN_SPACE_REFLECTION_TRACE_HLSLI
#define AE_SCREEN_SPACE_REFLECTION_TRACE_HLSLI

#include "include/coordinates.hlsli"

// The rows the per-frame block carries (include/per_frame.hlsli).
struct ScreenSpaceReflectionParams
{
    float4 trace;   // x max distance, y thickness, z max roughness, w max steps
    float4 history; // x 1 when the history holds the previous frame, y levels, zw size
    float4 lens;    // x projection[2][2], y projection[3][2], z 1 perspective / 0 orthographic
};

// Mirror rendering_engine::screen_space_reflection_edge_fade,
// _roughness_fade and _self_bias.
static const float SSR_EDGE_FADE = 0.1;
static const float SSR_ROUGHNESS_FADE = 0.25;
static const float SSR_SELF_BIAS = 0.002;

// The positive view depth of NDC depth `depth` through `lens`.
float ssr_view_depth(float depth, float4 lens)
{
    if (lens.z > 0.5)
    {
        float denominator = depth + lens.x;
        return abs(denominator) > 1e-12 ? lens.y / denominator : 3.0e38;
    }
    return lens.x != 0.0 ? (lens.y - depth) / lens.x : 0.0;
}

// The part of the reflection from clipStart to clipEnd, in the previous
// frame's clip space, past the near plane and inside the picture, as
// texture coordinate and NDC depth at both ends; false when its start is
// not.
bool ssr_clip(float4 clipStart, float4 clipEnd, out float3 start, out float3 end)
{
    start = (float3)0.0;
    end = (float3)0.0;
    // The near plane is at z = w.
    float startAhead = clipStart.w - clipStart.z;
    float endAhead = clipEnd.w - clipEnd.z;
    if (startAhead < 0.0 || clipStart.w <= 0.0)
    {
        return false;
    }
    if (endAhead < 0.0)
    {
        float t = startAhead / (startAhead - endAhead);
        clipEnd = clipStart + (clipEnd - clipStart) * t;
    }
    if (clipEnd.w <= 0.0)
    {
        return false;
    }
    float3 a = float3(ndc_to_uv(clipStart.xy / clipStart.w), clipStart.z / clipStart.w);
    float3 b = float3(ndc_to_uv(clipEnd.xy / clipEnd.w), clipEnd.z / clipEnd.w);
    if (any(a.xy < 0.0) || any(a.xy > 1.0))
    {
        return false;
    }
    float tMax = 1.0;
    float2 delta = b.xy - a.xy;
    [unroll] for (int axis = 0; axis < 2; ++axis)
    {
        if (delta[axis] > 0.0)
        {
            tMax = min(tMax, (1.0 - a[axis]) / delta[axis]);
        }
        else if (delta[axis] < 0.0)
        {
            tMax = min(tMax, -a[axis] / delta[axis]);
        }
    }
    start = a;
    end = lerp(a, b, tMax);
    return true;
}

// The nearest view depth of the texel of `level` of `history` holding
// first-level texel coordinate `texel`, the first level `size` texels.
float ssr_nearest(Texture2D history, float2 texel, uint level, uint2 size)
{
    int2 levelSize = int2(max(size >> level, (uint2)1u));
    int2 cell = clamp(int2(floor(texel)) >> level, (int2)0, levelSize - 1);
    return history.Load(int3(cell, int(level))).a;
}

// The parameter at which a ray from `origin`, moving `delta` per unit of
// it, leaves the cell of `cell` texels holding `position`, along one axis;
// past 1 when it does not move along that axis.
float ssr_cell_exit(float origin, float delta, float position, float cell)
{
    if (delta > 0.0)
    {
        return ((floor(position / cell) + 1.0) * cell - origin) / delta;
    }
    if (delta < 0.0)
    {
        return (floor(position / cell) * cell - origin) / delta;
    }
    return 2.0;
}

// Where a ray from `origin` along `delta` (texels per unit) leaves the cell
// of `level` it is in just past `t`, `nudge` past it.
float ssr_cell_end(float2 origin, float2 delta, float t, uint level, float nudge)
{
    float cell = float(1u << level);
    float probe = t + nudge;
    float2 at = origin + delta * probe;
    float exit = min(ssr_cell_exit(origin.x, delta.x, at.x, cell), ssr_cell_exit(origin.y, delta.y, at.y, cell));
    return clamp(exit, probe, 1.0);
}

// Traces the ray from start to end (texture coordinate and NDC depth)
// through `history` and returns whether it hit, with the hit's texture
// coordinate and its distance in texels of the first level.
bool ssr_trace(Texture2D history,
               ScreenSpaceReflectionParams params,
               float3 start,
               float3 end,
               out float2 hitUv,
               out float hitDistance)
{
    hitUv = (float2)0.0;
    hitDistance = 0.0;
    uint2 size = uint2(params.history.zw);
    uint maxLevel = uint(max(params.history.y, 1.0)) - 1u;
    float2 origin = start.xy * float2(size);
    float2 delta = (end.xy - start.xy) * float2(size);
    float rayLength = max(abs(delta.x), abs(delta.y));
    if (rayLength < 1.0)
    {
        return false;
    }
    float nudge = 0.001 / rayLength;
    uint maxSteps = uint(params.trace.w);
    float thickness = params.trace.y;

    // From the edge of the texel the ray starts in, the reflecting
    // surface's own.
    float t = ssr_cell_end(origin, delta, 0.0, 0u, nudge);
    uint level = 0u;
    [loop] for (uint i = 0u; i < maxSteps && t < 1.0; ++i)
    {
        // Every step stays inside one cell of its level.
        float next = ssr_cell_end(origin, delta, t, level, nudge);
        float3 from = lerp(start, end, t);
        float3 to = lerp(start, end, next);
        float nearest = ssr_nearest(history, origin + delta * (t + nudge), level, size);
        float fromDepth = ssr_view_depth(from.z, params.lens);
        float toDepth = ssr_view_depth(to.z, params.lens);
        float farthestRay = max(fromDepth, toDepth);
        if (farthestRay < nearest)
        {
            t = next;
            level = min(level + 1u, maxLevel);
            continue;
        }
        if (level > 0u)
        {
            --level;
            continue;
        }
        float bias = min(nearest * SSR_SELF_BIAS, thickness * 0.5);
        if (farthestRay >= nearest + bias && min(fromDepth, toDepth) <= nearest + thickness)
        {
            float span = toDepth - fromDepth;
            float f = span != 0.0 ? saturate((nearest - fromDepth) / span) : 0.0;
            hitUv = lerp(from.xy, to.xy, f);
            hitDistance = (t + (next - t) * f) * rayLength;
            return true;
        }
        t = next;
        if (toDepth < nearest)
        {
            level = min(1u, maxLevel);
        }
    }
    return false;
}

// The history mip a hit `hitDistance` texels away is read at for perceptual
// `roughness`.
float ssr_mip(float roughness, float hitDistance, float levels)
{
    float spread = max(roughness * roughness * hitDistance, 1.0);
    return clamp(log2(spread), 0.0, max(levels, 1.0) - 1.0);
}

// The weight a hit at uv blends over the probes' specular with.
float ssr_confidence(float2 uv, float roughness, float maxRoughness)
{
    if (maxRoughness <= 0.0)
    {
        return 0.0;
    }
    float2 edge = saturate(min(uv, 1.0 - uv) / SSR_EDGE_FADE);
    float rough = saturate((maxRoughness - roughness) / (maxRoughness * SSR_ROUGHNESS_FADE));
    return edge.x * edge.y * rough;
}

#endif // AE_SCREEN_SPACE_REFLECTION_TRACE_HLSLI
