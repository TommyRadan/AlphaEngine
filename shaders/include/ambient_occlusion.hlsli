// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// The screen-space ambient occlusion the lit materials darken their ambient
// and image-based light by (rendering_engine::ambient_occlusion_pass), bound
// by the scene pass in its per-frame group (set 0). Each texel holds the
// occlusion of the surface the depth pre-pass left at that pixel and that
// surface's view depth; a fragment of another surface (a transparent one in
// front, or one the pre-pass skipped) compares unequal and is not darkened,
// and so is every fragment while the pass does not run, when the group holds
// a texel of no surface instead.
#ifndef AE_AMBIENT_OCCLUSION_HLSLI
#define AE_AMBIENT_OCCLUSION_HLSLI

#include "include/bindings.hlsli"
#include "include/per_frame.hlsli"

[[vk::binding(BINDING_AMBIENT_OCCLUSION, 0)]] Texture2D u_ambient_occlusion;

// The relative view-depth difference within which a fragment is the
// surface the occlusion was computed for.
static const float AMBIENT_OCCLUSION_DEPTH_TOLERANCE = 0.02;

// The visibility, in [0, 1], of the fragment at @p svPosition (its
// SV_Position) whose positive view-space depth is @p viewDepth: the
// occlusion at its pixel when it is the surface that was computed there,
// else 1.
float screen_ambient_occlusion(float4 svPosition, float viewDepth)
{
    uint width;
    uint height;
    uint levels;
    u_ambient_occlusion.GetDimensions(0, width, height, levels);
    int2 pixel = min(int2(svPosition.xy), int2(width, height) - 1);
    float4 texel = u_ambient_occlusion.Load(int3(pixel, 0));
    bool same = abs(texel.y - viewDepth) <= AMBIENT_OCCLUSION_DEPTH_TOLERANCE * viewDepth;
    return same ? texel.x : 1.0;
}

// The same for a fragment at world position @p worldPosition, whose view
// depth the view's matrix gives.
float scene_ambient_occlusion(float4 svPosition, float3 worldPosition)
{
    float viewDepth = -mul(u_frame.viewMatrix, float4(worldPosition, 1.0)).z;
    return screen_ambient_occlusion(svPosition, viewDepth);
}

#endif // AE_AMBIENT_OCCLUSION_HLSLI
