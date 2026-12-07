// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// Pre-integrated subsurface scattering (after Penner & Borshukov 2011,
// "Pre-Integrated Skin Shading"): light entering a curved surface leaves
// it again some way off, so each light's diffuse term is the clamped
// cosine spread over the surface by the scattering profile, a Gaussian of
// the distance each channel travels. Over a surface of curvature k a
// distance d is an angle d * k, so the profile spreads the cosine by that
// angle around the terminator: it softens, and reddens where red travels
// farthest. rendering_engine/lighting/subsurface.hpp is the CPU twin of
// these functions, unit-tested against the integral they approximate.
#ifndef AE_SUBSURFACE_HLSLI
#define AE_SUBSURFACE_HLSLI

#include "include/constants.hlsli"
#include "include/per_frame.hlsli"

// The widest spread, in radians, the profile is drawn with: past it the
// closed form below leaves the integral, and a profile that wide wraps
// light around the whole surface.
static const float AE_SUBSURFACE_MAX_SPREAD = 1.0;

// The narrowest spread, so the closed form's division stays finite; a
// spread this small draws the plain clamped cosine.
static const float AE_SUBSURFACE_MIN_SPREAD = 1e-3;

// The surface's curvature (1 / its radius, per world unit) at the
// fragment: how fast the interpolated normal turns across the pixel
// against how far the position moves.
float subsurface_curvature(float3 geometricNormal, float3 worldPosition)
{
    float turn = length(fwidth(geometricNormal));
    float move = length(fwidth(worldPosition));
    return turn / max(move, 1e-6);
}

// The spread of each channel, in radians: the profile's radius scaled by
// its colour (the distance each channel scatters, as a fraction of the
// radius), over the surface's curvature.
float3 subsurface_spread(float3 color, float radius, float curvature)
{
    return clamp(color * (radius * curvature), AE_SUBSURFACE_MIN_SPREAD, AE_SUBSURFACE_MAX_SPREAD);
}

// The standard normal distribution's density and (Page's tanh fit of) its
// cumulative distribution.
float subsurface_normal_pdf(float x)
{
    return exp(-0.5 * x * x) * 0.3989422804;
}

float subsurface_normal_cdf(float x)
{
    return 0.5 + 0.5 * tanh(0.7978845608 * (x + 0.044715 * x * x * x));
}

// The clamped cosine max(N.L, 0) spread by a Gaussian of the given angle
// around the terminator: with u the angle of L above the terminator
// (sin u = N.L), the convolution's first-order closed form
// e^(-s^2/2) (sin u Phi(u/s) + s phi(u/s) cos u), within 0.02 of the
// integral up to a spread of half a radian and 0.08 at a whole one.
float subsurface_diffuse(float nDotL, float spread)
{
    float sine = clamp(nDotL, -1.0, 1.0);
    float cosine = sqrt(1.0 - sine * sine);
    float u = asin(sine) / spread;
    float term = sine * subsurface_normal_cdf(u) + spread * subsurface_normal_pdf(u) * cosine;
    return max(exp(-0.5 * spread * spread) * term, 0.0);
}

float3 subsurface_diffuse3(float nDotL, float3 spread)
{
    return float3(subsurface_diffuse(nDotL, spread.x),
                  subsurface_diffuse(nDotL, spread.y),
                  subsurface_diffuse(nDotL, spread.z));
}

// A shadow's penumbra widened per channel: light scattering under the
// surface reaches into the shadow, the channels that travel farthest
// (the colour's largest) most, so the shadow's edge takes the colour.
float3 subsurface_shadow(float shadow, float3 color)
{
    float s = saturate(shadow);
    return pow(((float3)(s)), 1.0 / (1.0 + color));
}

// The shadow the scattered light takes: within the spread of the
// terminator the surface shades itself, which the spread already
// integrates, while the shadow map, whose biases stop at the terminator,
// would cut the light that wraps past it. So the shadow lifts towards 1
// across the band the widest channel spreads over, ahead of the
// terminator and past it.
float subsurface_terminator_shadow(float shadow, float nDotL, float3 spread)
{
    float band = sin(max(spread.x, max(spread.y, spread.z)));
    return max(shadow, saturate(1.0 - nDotL / band));
}

// What scattering changes in one light's outgoing radiance against the
// plain BRDF (include/brdf.hlsli) times its shadow: the diffuse term's
// clamped cosine and shadow replaced by the spread ones, the Fresnel's
// share taken off as brdf takes it.
float3 subsurface_light_delta(float3 N,
                              float3 V,
                              float3 L,
                              float3 radiance,
                              float3 albedo,
                              float metalness,
                              float3 F0,
                              float f90,
                              float shadow,
                              float3 spread,
                              float3 color)
{
    float nDotL = dot(N, L);
    float3 halfway = V + L;
    float3 H = halfway * rsqrt(max(dot(halfway, halfway), 1e-8));
    float3 F = F0 + (f90 - F0) * pow(clamp(1.0 - max(dot(H, V), 0.0), 0.0, 1.0), 5.0);
    float3 kD = (((float3)(1.0)) - F) * (1.0 - metalness);
    float terminatorShadow = subsurface_terminator_shadow(shadow, nDotL, spread);
    float3 scattered = subsurface_diffuse3(nDotL, spread) * subsurface_shadow(terminatorShadow, color);
    float3 plain = ((float3)(max(nDotL, 0.0) * shadow));
    return kD * albedo / PI * radiance * (scattered - plain);
}

// The screen-space diffusion (rendering_engine::subsurface_scattering_pass)
// blurs a scattering surface's diffuse light across the screen while it
// runs (ViewGlobals.subsurface.x), for a material whose profile has a
// number in the profile table (rendering_engine::subsurface_profiles).
// The surface then lights each light's diffuse with the plain cosine,
// which the blur spreads, and hands the pass its diffuse and its other
// light apart on a checkerboard: the pixels whose x + y is even keep the
// diffuse, the others the rest, and every one the profile's number,
// negated, in its alpha, which no other surface writes below 0.
bool subsurface_split_active(float profile)
{
    return u_frame.subsurface.x > 0.5 && profile > 0.5;
}

// The plain diffuse of one light the split hands the diffusion, as brdf
// (include/brdf.hlsli) computes it, times its shadow.
float3 subsurface_light_diffuse(float3 N,
                                float3 V,
                                float3 L,
                                float3 radiance,
                                float3 albedo,
                                float metalness,
                                float3 F0,
                                float f90,
                                float shadow)
{
    float nDotL = max(dot(N, L), 0.0);
    float3 halfway = V + L;
    float3 H = halfway * rsqrt(max(dot(halfway, halfway), 1e-8));
    float3 F = F0 + (f90 - F0) * pow(clamp(1.0 - max(dot(H, V), 0.0), 0.0, 1.0), 5.0);
    float3 kD = (((float3)(1.0)) - F) * (1.0 - metalness);
    return kD * albedo / PI * radiance * nDotL * shadow;
}

// What shade_lit_surface (include/lit_shading.hlsli) leaves for the
// material's output: whether this fragment splits its light, and its
// diffuse light, lit and fogged as its whole colour is.
static bool ae_subsurface_split = false;
static float3 ae_subsurface_diffuse = ((float3)(0.0));

// The fragment's output at pixel position @p position: its colour and
// alpha unchanged unless it splits, else its diffuse or the rest of its
// colour by the checkerboard, with the profile's number in its alpha.
float4 subsurface_output(float3 color, float alpha, float2 position, float profile)
{
    if (!ae_subsurface_split)
    {
        return float4(color, alpha);
    }
    uint2 pixel = uint2(position);
    bool diffusePixel = ((pixel.x + pixel.y) & 1u) == 0u;
    float3 diffuse = min(ae_subsurface_diffuse, color);
    return float4(diffusePixel ? diffuse : max(color - diffuse, ((float3)(0.0))), -profile);
}

#endif // AE_SUBSURFACE_HLSLI
