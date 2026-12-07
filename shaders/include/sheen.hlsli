// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// The sheen lobe of KHR_materials_sheen, for cloth: the Charlie
// distribution (Estevez & Kulla 2017, "Production Friendly Microfacet
// Sheen BRDF") with Neubelt's visibility term (Neubelt & Pettineo 2013,
// "Crafting a Next-Gen Material Pipeline for The Order: 1886"). The lit
// shading (include/brdf.hlsli) draws it, and the shading tables' kernel
// (passes/ibl_brdf_lut.hlsl) integrates its directional albedo, so both
// read the same terms.
#ifndef AE_SHEEN_HLSLI
#define AE_SHEEN_HLSLI

#include "include/constants.hlsli"

// The smallest perceptual sheen roughness drawn: below it the Charlie
// distribution's exponent grows past what half precision and the shading
// tables' 64 rows resolve.
static const float AE_SHEEN_MIN_ROUGHNESS = 0.07;

// The Charlie distribution at N.H for a perceptual sheen roughness, whose
// alpha is its square.
float sheen_distribution_charlie(float nDotH, float roughness)
{
    float alpha = roughness * roughness;
    float inverseAlpha = 1.0 / alpha;
    float sin2h = max(1.0 - nDotH * nDotH, 0.0078125);
    return (2.0 + inverseAlpha) * pow(sin2h, inverseAlpha * 0.5) / (2.0 * PI);
}

// Neubelt's visibility term, the shadowing and masking with the BRDF's
// 1 / (4 N.L N.V) folded in.
float sheen_visibility_neubelt(float nDotL, float nDotV)
{
    return 1.0 / (4.0 * (nDotL + nDotV - nDotL * nDotV));
}

#endif // AE_SHEEN_HLSLI
