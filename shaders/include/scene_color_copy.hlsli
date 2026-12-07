// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// The copy of the view's opaque scene colour
// (rendering_engine::scene_color_copy), which the scene pass binds in its
// per-frame group (set 0) while a surface of the view reads it: the colour
// the opaque queue left, with a mip chain of averaged colour below it, and,
// in the first level's alpha, one minus the depth the queue left there, 0
// where it drew nothing. While no surface reads it the group binds a black
// texel with nothing behind it instead.
#ifndef AE_SCENE_COLOR_COPY_HLSLI
#define AE_SCENE_COLOR_COPY_HLSLI

#include "include/bindings.hlsli"
#include "include/per_frame.hlsli"
#include "include/texture_size.hlsli"

[[vk::binding(BINDING_SCENE_COLOR_COPY, 0)]] Texture2D scene_color_copy;

// The scene behind the pixel position pixel (an SV_Position's xy, or one
// moved off it), clamped to the copy, texel for texel: its colour, in rgb,
// and the view depth of the opaque surface there, in a, or 0 where there is
// none.
float4 scene_behind_at(float2 pixel)
{
    int2 size = texture_size(scene_color_copy, 0);
    int2 texel = clamp(int2(floor(pixel)), int2(0, 0), size - 1);
    float4 copy = scene_color_copy.Load(int3(texel, 0));
    if (copy.a <= 0.0)
    {
        return float4(copy.rgb, 0.0);
    }
    // The depth back into the view through the projection, whose jitter
    // moves x and y alone.
    float4 view = mul(u_frame.inverseProjectionMatrix, float4(0.0, 0.0, 1.0 - copy.a, 1.0));
    return float4(copy.rgb, max(-view.z / view.w, 0.0));
}

// Whether behind, what scene_behind_at read, holds a surface.
bool scene_behind_present(float4 behind)
{
    return behind.a > 0.0;
}

#endif // AE_SCENE_COLOR_COPY_HLSLI
