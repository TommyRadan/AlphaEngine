// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// The surface target the depth pre-pass draws beside its depth while a pass
// asks for it (rendering_engine/passes/surface_target.hpp, whose CPU twins
// these are): xy the unit world normal in the octahedral layout mapped to
// [0, 1], z the perceptual roughness, w 1 where a surface was drawn. A
// material's fragment stage compiled with AE_SURFACE_PREPASS returns
// surface_target_texel instead of lighting the surface.
#ifndef AE_SURFACE_TARGET_HLSLI
#define AE_SURFACE_TARGET_HLSLI

float2 surface_normal_encode(float3 n)
{
    float3 p = n / max(abs(n.x) + abs(n.y) + abs(n.z), 1e-8);
    float2 folded = p.xy;
    if (p.z < 0.0)
    {
        folded = (1.0 - abs(p.yx)) * float2(p.x >= 0.0 ? 1.0 : -1.0, p.y >= 0.0 ? 1.0 : -1.0);
    }
    return folded * 0.5 + 0.5;
}

float3 surface_normal_decode(float2 encoded)
{
    float2 f = encoded * 2.0 - 1.0;
    float3 n = float3(f.x, f.y, 1.0 - abs(f.x) - abs(f.y));
    if (n.z < 0.0)
    {
        n.xy = (1.0 - abs(n.yx)) * float2(n.x >= 0.0 ? 1.0 : -1.0, n.y >= 0.0 ? 1.0 : -1.0);
    }
    return normalize(n);
}

// The texel of a surface of unit world normal N and perceptual roughness.
float4 surface_target_texel(float3 N, float roughness)
{
    return float4(surface_normal_encode(N), saturate(roughness), 1.0);
}

#endif // AE_SURFACE_TARGET_HLSLI
