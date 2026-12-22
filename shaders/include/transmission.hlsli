// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// The light that passes through a lit surface (KHR_materials_transmission,
// KHR_materials_volume, KHR_materials_diffuse_transmission), after the
// glTF sample viewer's model: the copy of the view's opaque scene colour
// (rendering_engine::scene_color_copy), which the scene pass binds in its
// per-frame group (set 0) and reads through the reflection history's
// clamped trilinear sampler, refracted through the surface, thin-walled or
// through its volume, and blurred by its roughness; the light of the
// directional, point and spot lights behind the surface through a GGX lobe
// mirrored through it; the attenuation of what crosses a volume; and the
// diffuse light that reaches a thin surface lit from behind.
#ifndef AE_TRANSMISSION_HLSLI
#define AE_TRANSMISSION_HLSLI

#include "include/aerial_perspective.hlsli"
#include "include/bindings.hlsli"
#include "include/constants.hlsli"
#include "include/per_frame.hlsli"
#include "include/scene_color_copy.hlsli"
#include "include/screen_space_reflections.hlsli"

// The roughness the transmitted light spreads by: the surface's roughness
// scaled by its index of refraction, none at an index of 1, all of it from
// 1.5 on (the sample viewer's applyIorToRoughness).
float transmission_roughness(float roughness, float ior)
{
    return roughness * clamp(ior * 2.0 - 2.0, 0.0, 1.0);
}

// The vector a ray seen along V travels through a volume of the given
// thickness under the unit normal N before it leaves it: the refraction of
// -V into the volume, as long as the thickness in world units
// (modelScale, the length of each axis of the draw's model matrix, scales
// the thickness given in the mesh's units). Zero for a thin wall.
float3 transmission_ray(float3 N, float3 V, float thickness, float ior, float3 modelScale)
{
    float3 refracted = refract(-V, N, 1.0 / ior);
    float len = length(refracted);
    if (len <= 0.0)
    {
        return ((float3)(0.0));
    }
    return refracted / len * thickness * modelScale;
}

// What remains of radiance after crossing distance through a medium whose
// light turns attenuationColor after the distance 1 / inverseDistance
// (KHR_materials_volume's Beer's law); radiance unchanged with an inverse
// distance of 0, a medium that absorbs nothing.
float3 volume_attenuation(float3 radiance, float distance, float3 attenuationColor, float inverseDistance)
{
    if (inverseDistance <= 0.0)
    {
        return radiance;
    }
    float3 transmittance = exp(log(max(attenuationColor, ((float3)(1e-6)))) * (distance * inverseDistance));
    return radiance * transmittance;
}

// The opaque scene behind worldPosition seen through the surface: the scene
// colour copy where the ray leaves it, at the level its transmission
// roughness spreads it over, less the air between the camera and the surface,
// which the surface's own colour is seen through as a whole, attenuated by the
// volume it crosses. Times what the surface's specular lets through and its
// base colour, by the caller.
float3 transmission_scene_light(float3 worldPosition,
                                float3 ray,
                                float roughness,
                                float ior,
                                float3 attenuationColor,
                                float inverseAttenuationDistance)
{
    float4 clip = mul(u_frame.viewProjectionMatrix, float4(worldPosition + ray, 1.0));
    float2 ndc = clip.xy / max(clip.w, 1e-6);
    float2 uv = float2(ndc.x * 0.5 + 0.5, 0.5 - ndc.y * 0.5);
    uint width;
    uint height;
    uint levels;
    scene_color_copy.GetDimensions(0, width, height, levels);
    float lod = log2(float(max(width, height))) * transmission_roughness(roughness, ior);
    lod = min(lod, float(levels - 1));
    float3 behind =
        scene_color_copy.SampleLevel(screen_space_reflection_history_sampler, uv, lod).rgb;
    behind = light_behind_aerial_perspective(behind, worldPosition);
    return volume_attenuation(behind, length(ray), attenuationColor, inverseAttenuationDistance);
}

// The light one directional, point or spot light of the given radiance,
// reaching the surface along L, sends to V through it: a GGX lobe of the
// transmission roughness about L mirrored through the surface, times what
// its Fresnel leaves and its base colour (the sample viewer's
// getPunctualRadianceTransmission). The caller attenuates it by the volume.
float3 transmission_btdf(float3 N,
                         float3 V,
                         float3 L,
                         float3 radiance,
                         float3 albedo,
                         float roughness,
                         float ior,
                         float3 F0,
                         float f90)
{
    float transmissionRoughness = transmission_roughness(roughness, ior);
    float alpha = max(transmissionRoughness * transmissionRoughness, 1e-4);
    float a2 = alpha * alpha;
    float3 mirrored = normalize(L + 2.0 * N * dot(-L, N));
    float3 H = normalize(mirrored + V);
    float nDotH = clamp(dot(N, H), 0.0, 1.0);
    float nDotL = clamp(dot(N, mirrored), 0.0, 1.0);
    float nDotV = clamp(dot(N, V), 0.0, 1.0);
    float vDotH = clamp(dot(V, H), 0.0, 1.0);
    float denom = nDotH * nDotH * (a2 - 1.0) + 1.0;
    float distribution = a2 / (PI * denom * denom);
    float ggxV = nDotL * sqrt(nDotV * nDotV * (1.0 - a2) + a2);
    float ggxL = nDotV * sqrt(nDotL * nDotL * (1.0 - a2) + a2);
    float ggx = ggxV + ggxL;
    float visibility = ggx > 0.0 ? 0.5 / ggx : 0.0;
    float3 F = F0 + (f90 - F0) * pow(clamp(1.0 - vDotH, 0.0, 1.0), 5.0);
    return (((float3)(1.0)) - F) * albedo * distribution * visibility * radiance;
}

// The diffuse light one light of the given radiance, reaching the surface
// along L from behind it, scatters to the side being shaded through a thin
// surface of the given colour (KHR_materials_diffuse_transmission's
// Lambertian BTDF), before what the surface's Fresnel takes.
float3 diffuse_transmission_btdf(float3 N, float3 L, float3 radiance, float3 color)
{
    return color / PI * radiance * max(dot(-N, L), 0.0);
}

#endif // AE_TRANSMISSION_HLSLI
