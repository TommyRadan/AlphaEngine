// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// The shadows transparent surfaces cast (rendering_engine::translucent_shadow_mode),
// which the shadow casters' fragment stages write: compiled with
// AE_SHADOW_DITHER a caster covers a shadow-map texel only where its opacity
// exceeds the texel's dither threshold, so the receivers' filter averages its
// shadow to its opacity; compiled with AE_SHADOW_COLOR it writes the light
// it lets through and its depth into the directional light's transmittance
// map, whose blend keeps the least of each. rendering_engine's
// passes/translucent_shadow.hpp is the C++ twin.
#ifndef AE_TRANSLUCENT_SHADOW_HLSLI
#define AE_TRANSLUCENT_SHADOW_HLSLI

// The opacity a dithered caster must exceed to cover the shadow-map texel
// at pixel (SV_Position.xy): interleaved gradient noise (Jimenez 2014), in
// [0, 1), spread evenly over every few texels.
float translucent_shadow_dither_threshold(float2 pixel)
{
    float2 texel = floor(pixel);
    return frac(52.9829189 * frac(dot(texel, float2(0.06711056, 0.00583715))));
}

// The light a coloured caster lets through, per channel: all of it where
// the caster is clear, its colour where it is opaque.
float3 translucent_shadow_transmittance(float3 color, float opacity)
{
    return lerp((float3)(1.0), saturate(color), saturate(opacity));
}

// The transmittance map's texel a coloured caster writes at position
// (SV_Position): the light it lets through, and its light-space depth.
float4 translucent_shadow_texel(float3 color, float opacity, float4 position)
{
    return float4(translucent_shadow_transmittance(color, opacity), position.z);
}

#endif // AE_TRANSLUCENT_SHADOW_HLSLI
