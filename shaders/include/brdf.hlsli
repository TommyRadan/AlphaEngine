// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// Cook-Torrance microfacet terms for direct lighting: GGX normal
// distribution, Schlick-GGX geometry with the direct-lighting remap,
// Schlick Fresnel, and the combined diffuse + specular BRDF.
//
// Fresnel runs from F0 at normal incidence to f90 at grazing angles. A
// metal's f90 is 1; a dielectric's is the material's specular weight
// (KHR_materials_specular's specularFactor), which scales its F0 as well,
// so a surface mixes the two by its metalness (shade_lit_surface,
// include/lit_shading.hlsli).
#ifndef AE_BRDF_HLSLI
#define AE_BRDF_HLSLI

#include "include/constants.hlsli"
#include "include/sheen.hlsli"

float distribution_ggx(float3 N, float3 H, float roughness)
{
    float a = roughness * roughness;
    float a2 = a * a;
    float nDotH = max(dot(N, H), 0.0);
    float denom = nDotH * nDotH * (a2 - 1.0) + 1.0;
    return a2 / (PI * denom * denom);
}

float geometry_schlick_ggx(float nDotX, float roughness)
{
    float r = roughness + 1.0;
    float k = (r * r) / 8.0;
    return nDotX / (nDotX * (1.0 - k) + k);
}

float geometry_smith(float3 N, float3 V, float3 L, float roughness)
{
    float nDotV = max(dot(N, V), 0.0);
    float nDotL = max(dot(N, L), 0.0);
    return geometry_schlick_ggx(nDotV, roughness) * geometry_schlick_ggx(nDotL, roughness);
}

float3 fresnel_schlick(float cosTheta, float3 F0, float f90)
{
    return F0 + (f90 - F0) * pow(clamp(1.0 - cosTheta, 0.0, 1.0), 5.0);
}

// Fresnel with a roughness-aware ceiling so rough surfaces do not
// over-brighten at grazing angles under image-based lighting.
float3 fresnel_schlick_roughness(float cosTheta, float3 F0, float f90, float roughness)
{
    float3 Fr = max(((float3)(f90 * (1.0 - roughness))), F0);
    return F0 + (Fr - F0) * pow(clamp(1.0 - cosTheta, 0.0, 1.0), 5.0);
}

// Outgoing radiance from one light of the given incoming radiance, the
// specular reflectance running from F0 to f90.
float3 brdf(float3 N,
            float3 V,
            float3 L,
            float3 radiance,
            float3 albedo,
            float metalness,
            float roughness,
            float3 F0,
            float f90)
{
    float nDotL = max(dot(N, L), 0.0);
    if (nDotL <= 0.0)
    {
        return ((float3)(0.0));
    }
    float3 H = normalize(V + L);
    float NDF = distribution_ggx(N, H, roughness);
    float G = geometry_smith(N, V, L, roughness);
    float3 F = fresnel_schlick(max(dot(H, V), 0.0), F0, f90);

    float3 numerator = NDF * G * F;
    float denominator = 4.0 * max(dot(N, V), 0.0) * nDotL + 0.0001;
    float3 specular = numerator / denominator;

    // Energy left over after the Fresnel reflection becomes
    // diffuse; pure metals have no diffuse term.
    float3 kD = (((float3)(1.0)) - F) * (1.0 - metalness);
    return (kD * albedo / PI + specular) * radiance * nDotL;
}

// The clear coat's reflectance at normal incidence: the layer is a
// dielectric of index 1.5 (KHR_materials_clearcoat), its f90 1.
static const float AE_CLEARCOAT_F0 = 0.04;

// Outgoing radiance from one light off a clear coat of the given
// roughness over normal N: its specular lobe alone, without the factor
// that says how much of the layer there is, nor what it takes from the
// surface below (shade_lit_surface, include/lit_shading.hlsli).
float3 clearcoat_brdf(float3 N, float3 V, float3 L, float3 radiance, float roughness)
{
    float nDotL = max(dot(N, L), 0.0);
    if (nDotL <= 0.0)
    {
        return ((float3)(0.0));
    }
    float3 H = normalize(V + L);
    float NDF = distribution_ggx(N, H, roughness);
    float G = geometry_smith(N, V, L, roughness);
    float3 F = fresnel_schlick(max(dot(H, V), 0.0), ((float3)(AE_CLEARCOAT_F0)), 1.0);
    float3 specular = NDF * G * F / (4.0 * max(dot(N, V), 0.0) * nDotL + 0.0001);
    return specular * radiance * nDotL;
}

// Outgoing radiance from one light off a sheen of the given colour and
// perceptual roughness (clamped to AE_SHEEN_MIN_ROUGHNESS by the caller)
// over normal N: its lobe alone, without what it takes from the surface
// below (shade_lit_surface, include/lit_shading.hlsli).
float3 sheen_brdf(float3 N, float3 V, float3 L, float3 radiance, float3 color, float roughness)
{
    float nDotL = max(dot(N, L), 0.0);
    if (nDotL <= 0.0)
    {
        return ((float3)(0.0));
    }
    float nDotV = max(dot(N, V), 1e-4);
    float3 H = normalize(V + L);
    float distribution = sheen_distribution_charlie(max(dot(N, H), 0.0), roughness);
    float visibility = sheen_visibility_neubelt(nDotL, nDotV);
    return color * distribution * visibility * radiance * nDotL;
}

#endif // AE_BRDF_HLSLI
