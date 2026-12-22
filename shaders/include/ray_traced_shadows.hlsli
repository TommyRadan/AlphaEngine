// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// The sun's ray-traced shadow (rendering_engine::ray_traced_shadow_pass),
// bound by the scene pass in its per-frame group (set 0). Each texel holds
// whether the surface the depth pre-pass left at that pixel sees the sun
// (red: 1 lit, 0 shadowed), that surface's view depth (green) and the index
// of the directional light it was traced toward (blue). A fragment of
// another surface (a transparent one in front, or one the pre-pass skipped),
// a fragment lit by another light, and every fragment while the pass does
// not run, when the group holds a texel of no surface instead, take the
// cascaded shadow maps' term.
#ifndef AE_RAY_TRACED_SHADOWS_HLSLI
#define AE_RAY_TRACED_SHADOWS_HLSLI

#include "include/bindings.hlsli"
#include "include/per_frame.hlsli"
#include "include/shadows.hlsli"

[[vk::binding(BINDING_RAY_TRACED_SHADOWS, 0)]] Texture2D u_ray_traced_shadows;

// The relative view-depth difference within which a fragment is the
// surface the shadow was traced for.
static const float RAY_TRACED_SHADOW_DEPTH_TOLERANCE = 0.02;

// The shadow term, 1 lit and 0 shadowed, of directional light lightIndex
// along L at the fragment at svPosition (its SV_Position) and worldPosition
// with shading normal N: the traced one where the fragment is the surface it
// was traced for, the cascades' (directional_shadow) everywhere else, and on
// the reduced lit path (AE_REDUCED_LIT, include/lit_shading.hlsli).
float sun_shadow(float4 svPosition, float3 worldPosition, int lightIndex, float3 N, float3 L)
{
#ifndef AE_REDUCED_LIT
    uint width;
    uint height;
    uint levels;
    u_ray_traced_shadows.GetDimensions(0, width, height, levels);
    int2 pixel = min(int2(svPosition.xy), int2(width, height) - 1);
    float4 texel = u_ray_traced_shadows.Load(int3(pixel, 0));
    float viewDepth = -mul(u_frame.viewMatrix, float4(worldPosition, 1.0)).z;
    bool same = abs(texel.y - viewDepth) <= RAY_TRACED_SHADOW_DEPTH_TOLERANCE * viewDepth;
    if (same && int(texel.z + 0.5) == lightIndex)
    {
        return texel.x;
    }
#endif
    return directional_shadow(worldPosition, lightIndex, N, L);
}

#endif // AE_RAY_TRACED_SHADOWS_HLSLI
