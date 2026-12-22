// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// The water material (rendering_engine/water/water_material.hpp): a grid of
// the still surface, each vertex moved by up to four Gerstner waves
// (rendering_engine/water/water_waves.hpp) at the instance's clock, lit as
// the standard material lights its surfaces (include/lit_shading.hlsli)
// with the reflectance of water, over the body colour the water scatters
// back and the scene behind it.
//
// Where the scene pass copied the opaque scene behind the water
// (include/scene_color_copy.hlsli), the fragment stage sees it through the
// water: shifted by the surface's normal, unless what the shift reaches
// lies in front of the water; dimmed, colour by colour, by what the water
// absorbs along the view's path through it, the body colour scattering back
// in its place; and covered in foam where the water above it grows shallow.
// Where no opaque surface lies behind it, without a copy, and from below,
// the water blends over what lies behind it by how much its body hides.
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

#include "include/aerial_perspective.hlsli"
#include "include/lit_shading.hlsli"
#include "include/scene_color_copy.hlsli"

static const float WATER_GRAVITY = 9.81;
static const float WATER_TWO_PI = 6.28318530718;
// The reflectance of water (an index of refraction of 1.33) at normal
// incidence.
static const float WATER_F0 = 0.02;
// The colour and roughness of foam.
static const float3 WATER_FOAM_COLOR = float3(0.9, 0.92, 0.92);
static const float WATER_FOAM_ROUGHNESS = 0.7;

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

// A pattern in [0, 1] drifting over the still surface, which breaks the
// foam's edge into patches.
float water_foam_pattern(float2 position, float time)
{
    float a = sin(position.x * 1.7 + time * 0.9) * sin(position.y * 2.3 - time * 0.7);
    float b = sin((position.x + position.y) * 3.1 - time * 1.3) * sin((position.x - position.y) * 2.7 + time * 1.1);
    return saturate(0.5 + 0.3 * a + 0.2 * b);
}

// What the fragment sees through the water: whether an opaque surface lies
// behind it, the scene behind it and the length of the view's path under
// the water to it.
struct water_view_through
{
    bool present;
    float3 color;
    float path;
};

// The scene behind seen through the fragment at svPosition, viewDepth in
// front of the eye and pathScale metres of the view's path per metre of
// view depth, its view shifted by shift pixels where the shift reaches a
// surface behind the water.
water_view_through water_look_through(float2 svPosition, float viewDepth, float pathScale, float2 shift)
{
    float4 here = scene_behind_at(svPosition);
    float4 shifted = scene_behind_at(svPosition + shift * saturate((here.a - viewDepth) * pathScale));
    float4 behind = shifted.a > viewDepth ? shifted : here;
    water_view_through through;
    through.present = scene_behind_present(here);
    through.color = behind.rgb;
    through.path = max(behind.a - viewDepth, 0.0) * pathScale;
    return through;
}

vertex_output vs_main(vertex_input input)
{
    vertex_output output = lit_vertex(input);
    ae_material_fragment(output);
    // The waves are a pattern of the world: evaluated at the world
    // position, the render origin added back.
    float2 still = output.worldPosition.xy + material_param(clock).yz;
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
    float3 toEye = input.cameraPosition - input.worldPosition;
    float3 V = normalize(toEye);
    float fresnel = fresnel_schlick(saturate(dot(N, V)), ((float3)(WATER_F0)), 1.0).x;

    lit_surface lit;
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

    float viewDepth = -mul(u_frame.viewMatrix, float4(input.worldPosition, 1.0)).z;
    // The view's path under the water runs as much farther than the view
    // depth grows as the eye's distance to the fragment exceeds its depth.
    float pathScale = length(toEye) / max(viewDepth, 1e-4);
    // The normal's tilt across the picture shifts the view through the
    // water, by up to the refraction's share of the picture's height, less
    // over shallows, so a shore does not show what lies above the water.
    float3 viewNormal = mul((float3x3)u_frame.viewMatrix, N);
    float2 shift = float2(viewNormal.x, -viewNormal.y) * (surface.w * u_frame.viewport.y);
    water_view_through through = water_look_through(input.position.xy, viewDepth, pathScale, shift);
    bool seesBehind = front_facing && viewDepth > 0.0 && through.present;

    float3 transmittance = exp(-material_param(absorption).rgb * through.path);
    // The foam where the water over what lies behind it is shallow,
    // broken into patches.
    float4 foamParams = material_param(foam);
    float column = through.path * abs(V.z);
    float shore = 1.0 - saturate(column / max(foamParams.x, 1e-3));
    float patches = saturate((shore - 0.6 * water_foam_pattern(still, time)) / 0.4);
    float foam = select(seesBehind, saturate(foamParams.y) * patches, 0.0);

    // Over an opaque surface, the body scatters back what the water absorbs
    // of the light that reaches it, the foam covers both, and what lies
    // behind shows through what the surface does not reflect, unlit by the
    // water's lights (as its emission, ahead of the air and the fog, without
    // the air it was already seen through). Elsewhere what lies
    // behind shows through what the surface neither reflects nor hides in its
    // body, by the blend, which weighs the colour by the opacity so the
    // reflection is not dimmed by it. The two pick their inputs, not a branch
    // of their own: lavapipe faults on the lit shading in both sides of a
    // branch that a draw's pixels split on.
    lit.albedo = select(seesBehind,
                        lerp(body.rgb * (1.0 - transmittance), WATER_FOAM_COLOR, foam),
                        body.rgb * saturate(body.a));
    lit.roughness = lerp(surface.x, WATER_FOAM_ROUGHNESS, foam);
    float3 behind = light_behind_aerial_perspective(through.color, input.worldPosition);
    lit.emissive = select(seesBehind, behind * transmittance * ((1.0 - fresnel) * (1.0 - foam)), (float3)0.0);
    float3 color = shade_lit_surface(lit, input, front_facing, environment.x > 0.5, environment.y);
    float opacity = select(seesBehind, 1.0, 1.0 - (1.0 - fresnel) * (1.0 - saturate(body.a)));
    color -= (1.0 - opacity) * air_light(input.worldPosition, input.cameraPosition);
    return float4(color / max(opacity, 1e-3), opacity);
}
