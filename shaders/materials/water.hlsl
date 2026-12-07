// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// The water material (rendering_engine/water/water_material.hpp): a grid of
// the still surface, each vertex moved by up to four Gerstner waves
// (rendering_engine/water/water_waves.hpp) at the instance's clock, lit as
// the standard material lights its surfaces (include/lit_shading.hlsli)
// with the reflectance of water, over the body colour the water scatters
// back.
//
// The vertex stage leaves out each wave too short for the grid around the
// vertex, whose spacing the vertex's texture coordinate's x holds, and
// hands the fragment stage the point of the still surface it moved, in
// texCoord; the fragment stage takes the normal there from every wave and
// from four ripples shorter still, which shade the surface without moving
// it, each faded out as it grows too short for the pixel.

#include "include/per_material.hlsli"
#include "include/lit_vertex.hlsli"

#define irradianceMap material_texture_cube(environment_irradiance)
#define irradianceMap_sampler material_sampler(environment_irradiance)
#define prefilteredMap material_texture_cube(environment_prefiltered)
#define prefilteredMap_sampler material_sampler(environment_prefiltered)
#define brdfLut material_texture_2d(environment_brdf)
#define brdfLut_sampler material_sampler(environment_brdf)

#include "include/lit_shading.hlsli"

static const float WATER_GRAVITY = 9.81;
static const float WATER_TWO_PI = 6.28318530718;
// The reflectance of water (an index of refraction of 1.33) at normal
// incidence.
static const float WATER_F0 = 0.02;

// What the waves add up to at a point of the still surface: the offset
// (xy along the waves, z up) and the sums the normal is built from.
struct water_sums
{
    float3 offset;
    // Sum of D k A cos: minus the slope of the height.
    float2 slope;
    // Sum of k h sin: how much the horizontal offset gathers the surface.
    float gather;
};

// How much of a wave of the given wavelength a surface sampled every
// spacing metres keeps: all of it at eight samples a wavelength or more,
// none at four or fewer.
float water_wave_weight(float wavelength, float spacing)
{
    return saturate(wavelength / (4.0 * spacing) - 1.0);
}

void water_add_wave(inout water_sums sums,
                    float2 position,
                    float time,
                    float2 direction,
                    float wavenumber,
                    float amplitude,
                    float horizontal,
                    float spacing)
{
    if (wavenumber <= 0.0)
    {
        return;
    }
    float weight = water_wave_weight(WATER_TWO_PI / wavenumber, spacing);
    float phase = wavenumber * dot(direction, position) - sqrt(WATER_GRAVITY * wavenumber) * time;
    float c = cos(phase);
    float s = sin(phase);
    amplitude *= weight;
    horizontal *= weight;
    sums.offset += float3(direction * (horizontal * c), amplitude * s);
    sums.slope += direction * (wavenumber * amplitude * c);
    sums.gather += wavenumber * horizontal * s;
}

// The waves at the still point position at time, those shorter than the
// sampling at spacing metres left out.
water_sums water_waves(float2 position, float time, float spacing)
{
    water_sums sums;
    sums.offset = ((float3)(0.0));
    sums.slope = ((float2)(0.0));
    sums.gather = 0.0;
    float4 horizontal = material_param(wave_horizontal);
    float4 wave = material_param(wave0);
    water_add_wave(sums, position, time, wave.xy, wave.z, wave.w, horizontal.x, spacing);
    wave = material_param(wave1);
    water_add_wave(sums, position, time, wave.xy, wave.z, wave.w, horizontal.y, spacing);
    wave = material_param(wave2);
    water_add_wave(sums, position, time, wave.xy, wave.z, wave.w, horizontal.z, spacing);
    wave = material_param(wave3);
    water_add_wave(sums, position, time, wave.xy, wave.z, wave.w, horizontal.w, spacing);
    return sums;
}

// Adds to sums' slope four ripples, shorter than the waves, which run at
// angles to the first wave (or along +X with none): the longest of the
// given wavelength, each next one shorter, all of the given slope.
void water_add_ripples(inout water_sums sums, float2 position, float time, float spacing)
{
    float4 surface = material_param(surface);
    float strength = surface.y;
    float longest = surface.z;
    if (strength <= 0.0 || longest <= 0.0)
    {
        return;
    }
    float4 first = material_param(wave0);
    float2 wind = first.z > 0.0 ? first.xy : float2(1.0, 0.0);
    static const float4 angles = float4(0.35, -0.55, 1.1, -1.4);
    static const float4 lengths = float4(1.0, 0.71, 0.53, 0.37);
    [unroll] for (int i = 0; i < 4; ++i)
    {
        float s = sin(angles[i]);
        float c = cos(angles[i]);
        float2 direction = float2(c * wind.x - s * wind.y, s * wind.x + c * wind.y);
        float wavelength = longest * lengths[i];
        float wavenumber = WATER_TWO_PI / wavelength;
        float phase = wavenumber * dot(direction, position) - sqrt(WATER_GRAVITY * wavenumber) * time;
        float weight = water_wave_weight(wavelength, spacing);
        sums.slope += direction * (strength * weight * cos(phase));
    }
}

float3 water_normal(water_sums sums)
{
    return normalize(float3(-sums.slope, 1.0 - sums.gather));
}

vertex_output vs_main(vertex_input input)
{
    vertex_output output = lit_vertex(input);
    ae_material_fragment(output);
    float2 still = output.worldPosition.xy;
    water_sums sums = water_waves(still, material_param(clock).x, max(input.uv.x, 1e-3));
    float3 world = output.worldPosition + sums.offset;
    output.worldPosition = world;
    output.worldNormal = water_normal(sums);
    output.texCoord = still;
    output.position = mul(u_frame.viewProjectionMatrix, float4(world, 1.0));
    return output;
}

float4 ps_main(vertex_output input, bool front_facing : SV_IsFrontFace) : SV_Target0
{
    ae_material_fragment(input);
    float2 still = input.texCoord;
    // The metres of the still surface a pixel spans, below which a wave
    // fades out of the shading.
    float footprint = max(max(length(ddx(still)), length(ddy(still))), 1e-4);
    float time = material_param(clock).x;
    water_sums sums = water_waves(still, time, footprint);
    water_add_ripples(sums, still, time, footprint);
    float3 N = water_normal(sums);
    // Seen from below, the surface is lit on its underside.
    N = front_facing ? N : -N;

    float4 body = material_param(body);
    float4 surface = material_param(surface);
    float3 V = normalize(input.cameraPosition - input.worldPosition);
    float fresnel = fresnel_schlick(saturate(dot(N, V)), ((float3)(WATER_F0)), 1.0).x;
    // What lies behind shows through what the surface neither reflects
    // nor hides in its body.
    float opacity = 1.0 - (1.0 - fresnel) * (1.0 - saturate(body.a));

    lit_surface lit;
    lit.albedo = body.rgb * saturate(body.a);
    lit.metalness = 0.0;
    lit.roughness = surface.x;
    lit.occlusion = 1.0;
    lit.normal = N;
    lit.emissive = ((float3)(0.0));
    lit.dielectric_f0 = ((float3)(WATER_F0));
    lit.specular_weight = 1.0;
    lit.clearcoat = 0.0;
    lit.clearcoat_roughness = 0.0;
    lit.clearcoat_normal = N;

    float4 environment = material_param(environment);
    float3 color = shade_lit_surface(lit, input, front_facing, environment.x > 0.5, environment.y);
    // The blend weighs the colour by the opacity, and the reflection is
    // not to be dimmed by it.
    return float4(color / max(opacity, 1e-3), opacity);
}
