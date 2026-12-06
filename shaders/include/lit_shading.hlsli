// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// The lighting of the lit surfaces, the standard material
// (materials/standard.hlsl) and the material graphs
// (include/material_graph.hlsli), over what their own code works out of a
// fragment, its lit_surface: the decals of the fragment's light cluster
// blended into its albedo, normal, roughness and metalness
// (include/decals.hlsli), then Cook-Torrance direct lighting for the
// packed directional lights and the point and spot lights of the
// fragment's light cluster (with the directional shadow and the point and
// spot lights' atlas shadows), its rect lights through linearly
// transformed cosines (include/area_lights.hlsli), image-based ambient
// from the environment tables when one is attached, its diffuse light from the draw's lightmap
// where it has one (include/baked_lighting.hlsli), occluded by the
// surface's own occlusion or the screen's, emissive, and distance fog
// unless NO_FOG is set.
//
// The includer declares the environment's maps before it includes this
// file, under the names ibl_ambient samples: irradianceMap (a TextureCube,
// the diffuse irradiance), prefilteredMap (a TextureCube, the prefiltered
// specular mip chain) and brdfLut (a Texture2D, the shading tables: the
// split-sum environment BRDF table and the two LTC tables side by side,
// rendering_engine/lighting/shading_tables.hpp), each with its
// SamplerState as <name>_sampler; resources or macros that read its own
// material's.
#ifndef AE_LIT_SHADING_HLSLI
#define AE_LIT_SHADING_HLSLI

#include "include/bindings.hlsli"
#include "include/per_frame.hlsli"
#include "include/lights.hlsli"
#include "include/light_clusters.hlsli"
#include "include/decals.hlsli"
#include "include/shadows.hlsli"
#include "include/fog.hlsli"
#include "include/area_lights.hlsli"
#include "include/brdf.hlsli"
#include "include/ambient_occlusion.hlsli"
#include "include/baked_lighting.hlsli"
#include "include/local_reflections.hlsli"
#include "include/screen_space_reflections.hlsli"
#include "include/lit_vertex.hlsli"

// What a lit surface's own code works out of a fragment, before it is lit.
struct lit_surface
{
    float3 albedo;
    float metalness;
    // Perceptual roughness, clamped away from zero by the lighting.
    float roughness;
    // Ambient occlusion: 0 hides the environment, 1 leaves it.
    float occlusion;
    // The unit world-space shading normal, on the side being shaded.
    float3 normal;
    float3 emissive;
    // The reflectance of its dielectric part at normal incidence: from its
    // index of refraction, tinted by its specular colour and at most 1
    // (KHR_materials_ior, KHR_materials_specular); 0.04 for an index of
    // 1.5 and white.
    float3 dielectric_f0;
    // Scales its dielectric specular, F0 and f90 alike (specularFactor); 1
    // leaves it.
    float specular_weight;
};

// Geometric specular anti-aliasing (Tokuyoshi & Kaplanyan 2019,
// "Improved Geometric Specular Antialiasing"). Sub-pixel curvature
// of the shading normal turns a near-mirror surface into a
// flickering highlight as the camera moves, and MSAA cannot help
// because the aliasing is in the shading function, not the geometry
// edge. Estimate the screen-space variance of N from its
// derivatives, fold it into the GGX alpha as extra lobe width, and
// hand back a widened perceptual roughness. The result is always
// >= the input, so it acts as a per-pixel roughness floor.
float specular_aa_roughness(float3 N, float roughness)
{
    const float screenVariance = 0.25; // SIGMA^2, kernel strength
    const float maxKernel = 0.18;      // KAPPA, ceiling on added width
    float3 dndx = ddx(N);
    float3 dndy = ddy(N);
    float variance = screenVariance * (dot(dndx, dndx) + dot(dndy, dndy));
    float kernel = min(2.0 * variance, maxKernel);
    // Filter in GGX-alpha space (alpha = perceptual^2), then map the
    // widened alpha back to a perceptual roughness for the rest of
    // the shader (the IBL LOD select and the GGX re-square).
    float alpha = roughness * roughness;
    float filteredAlpha = sqrt(alpha * alpha + kernel);
    return sqrt(filteredAlpha);
}

// The shading tables (brdfLut) hold three 64 x 64 tiles side by side, in
// one mip, laid out as rendering_engine/lighting/shading_tables.hpp says:
// the split-sum environment BRDF table, then the LTC tables' inverse
// transforms and magnitudes. Each read is at level 0 and clamped to its
// tile's outer texel centres, so no tile blends into another.
static const float AE_SHADING_TABLE_SIZE = 64.0;
static const float AE_SHADING_TABLE_WIDTH = 3.0 * AE_SHADING_TABLE_SIZE;

// The split-sum environment BRDF table at (N.V, roughness): its texels and
// filter weights are those of the table sampled alone with clamped
// addressing, the coordinate clamped to the tile's outer texel centres.
float2 shading_table_brdf(float nDotV, float roughness)
{
    float x = clamp(nDotV * AE_SHADING_TABLE_SIZE, 0.5, AE_SHADING_TABLE_SIZE - 0.5);
    return brdfLut.SampleLevel(brdfLut_sampler, float2(x / AE_SHADING_TABLE_WIDTH, roughness), 0.0).rg;
}

// The LTC cell for a surface of roughness at N.V: the cell coordinates
// (roughness, sqrt(1 - N.V)) scaled onto the texel centres of the LTC
// tiles, as rendering_engine::sample_ltc_tables samples them.
void shading_table_ltc(float roughness, float nDotV, out float4 inverse, out float2 magnitude)
{
    float last = AE_SHADING_TABLE_SIZE - 1.0;
    float x = saturate(roughness) * last + 0.5;
    float y = (sqrt(saturate(1.0 - nDotV)) * last + 0.5) / AE_SHADING_TABLE_SIZE;
    float2 matrixCoord = float2((AE_SHADING_TABLE_SIZE + x) / AE_SHADING_TABLE_WIDTH, y);
    float2 magnitudeCoord = float2((2.0 * AE_SHADING_TABLE_SIZE + x) / AE_SHADING_TABLE_WIDTH, y);
    inverse = brdfLut.SampleLevel(brdfLut_sampler, matrixCoord, 0.0);
    magnitude = brdfLut.SampleLevel(brdfLut_sampler, magnitudeCoord, 0.0).xy;
}

// Image-based ambient: diffuse irradiance plus prefiltered specular
// weighted by the split-sum environment BRDF, scaled by intensity. The
// prefiltered cube is the skybox mip chain, so perceptual roughness
// selects the LOD.
float3 ibl_ambient(float3 worldPosition,
                   float3 N,
                   float3 V,
                   float3 albedo,
                   float metalness,
                   float roughness,
                   float3 F0,
                   float f90,
                   float4 bakedCoord,
                   float intensity)
{
    float nDotV = max(dot(N, V), 0.0);
    float3 F = fresnel_schlick_roughness(nDotV, F0, f90, roughness);
    float3 kD = (1.0 - F) * (1.0 - metalness);

    // The draw's lightmap, where it has one, stands in for the
    // environment's irradiance.
    float3 irradiance = scene_diffuse_irradiance(
        worldPosition, N, bakedCoord, irradianceMap.Sample(irradianceMap_sampler, N).rgb);
    float3 diffuse = irradiance * albedo;

    float3 R = reflect(-V, N);
    uint width;
    uint height;
    uint levels;
    prefilteredMap.GetDimensions(0, width, height, levels);
    float maxLod = float(levels - 1);
    float3 prefiltered = prefilteredMap.SampleLevel(prefilteredMap_sampler, R, roughness * maxLod).rgb;
    // The local reflection probes around the surface take over from the
    // environment where their boxes reach.
    prefiltered = local_reflections(worldPosition, R, roughness, prefiltered);
    // What the reflection meets on screen takes over from both where the
    // trace through the previous frame finds it.
    prefiltered = screen_space_reflections(worldPosition, R, roughness, prefiltered);
    float2 envBrdf = shading_table_brdf(nDotV, roughness);
    float3 specular = prefiltered * (F * envBrdf.x + f90 * envBrdf.y);

    return (kD * diffuse + specular) * intensity;
}

// The lit colour of surface at the fragment input, before its alpha: the
// image-based ambient where ibl_enabled (scaled by ibl_intensity), else
// the scene's flat ambient, its diffuse light the draw's lightmap where it
// has one. front_facing is the fragment's facing, whose
// side of the interpolated normal the decals' angle fade reads.
float3 shade_lit_surface(lit_surface surface,
                         vertex_output input,
                         bool front_facing,
                         bool ibl_enabled,
                         float ibl_intensity)
{
    float3 albedo = surface.albedo;
    float metalness = surface.metalness;
    float roughness = surface.roughness;
    float3 N = surface.normal;

    // The decals of the fragment's cluster paint over the surface before
    // it is lit, so they light and shadow as the surface does. Their angle
    // fade reads the interpolated normal, on the side being shaded.
    DecalSurface decalSurface;
    decalSurface.albedo = albedo;
    decalSurface.normal = N;
    decalSurface.roughness = roughness;
    decalSurface.metalness = metalness;
    float3 geometricNormal = normalize(input.worldNormal);
    apply_decals(input.worldPosition, front_facing ? geometricNormal : -geometricNormal, decalSurface);
    albedo = decalSurface.albedo;
    N = decalSurface.normal;
    roughness = decalSurface.roughness;
    metalness = decalSurface.metalness;

    // Clamp roughness away from zero so the GGX denominator and
    // the specular highlight stay finite.
    roughness = clamp(roughness, 0.04, 1.0);
    // Widen roughness by the sub-pixel normal variance so sharp
    // metals stop shimmering as the camera moves. Runs after the
    // clamp so it can only ever roughen further.
    roughness = specular_aa_roughness(N, roughness);
    float3 V = normalize(input.cameraPosition - input.worldPosition);
    // A metal reflects its albedo, from F0 to 1; the dielectric part its
    // own F0, both scaled by its specular weight.
    float3 F0 = lerp(surface.dielectric_f0 * surface.specular_weight, albedo, metalness);
    float f90 = lerp(surface.specular_weight, 1.0, metalness);

    float3 Lo = ((float3)(0.0));

    for (int i = 0; i < u_lights.counts.x; ++i)
    {
        float3 L = normalize(-u_lights.directional[i].direction.xyz);
        float3 radiance = u_lights.directional[i].color.rgb;
        float shadow = directional_shadow(input.worldPosition, i, N, L);
        Lo += shadow * brdf(N, V, L, radiance, albedo, metalness, roughness, F0, f90);
    }

    // The LTC cell of the surface, for the rect lights.
    float4 ltcInverse = float4(1.0, 0.0, 0.0, 1.0);
    float2 ltcMagnitude = float2(1.0, 0.0);
    float nDotV = clamp(dot(N, V), 1e-4, 1.0);
    if (u_lights.counts.w > 0)
    {
        shading_table_ltc(roughness, nDotV, ltcInverse, ltcMagnitude);
    }
    float3 rectKD = (((float3)(1.0)) - fresnel_schlick(nDotV, F0, f90)) * (1.0 - metalness);

    // The point, spot and rect lights of this fragment's cluster, in
    // packed order: its point lights first, then its spot lights, then its
    // rect lights.
    uint2 cluster = light_cluster(input.worldPosition);
    for (uint k = 0u; k < cluster.y; ++k)
    {
        int index = int(light_cluster_indices[cluster.x + k]);
        LocalLight light = local_lights[index];
        float3 toLight = light.position.xyz - input.worldPosition;
        float dist = length(toLight);
        if (index < u_lights.counts.y)
        {
            int i = index;
            float atten = local_light_falloff(light, dist);
            if (atten <= 0.0)
            {
                continue;
            }
            float3 L = toLight / max(dist, 0.0001);
            float3 radiance = light.color.rgb * atten;
            float shadow = point_shadow(input.worldPosition, i, N, L);
            Lo += shadow * brdf(N, V, L, radiance, albedo, metalness, roughness, F0, f90);
        }
        else if (index >= u_lights.counts.y + u_lights.counts.z)
        {
            float window = range_window(dist, light.attenuation.x);
            if (window <= 0.0)
            {
                continue;
            }
            AreaLightIntegrals rect = rect_light_integrals(input.worldPosition,
                                                           N,
                                                           V,
                                                           light.position.xyz,
                                                           light.direction.xyz,
                                                           light.cone.xyz,
                                                           light.direction.w > 0.5,
                                                           ltcInverse,
                                                           ltcMagnitude);
            float3 specular = F0 * rect.specular.x + (f90 - F0) * rect.specular.y;
            Lo += light.color.rgb * window * (rectKD * albedo * rect.diffuse + specular);
        }
        else
        {
            int i = index - u_lights.counts.y;
            float3 L = toLight / max(dist, 0.0001);
            float atten = spot_attenuation(light, L, dist);
            if (atten <= 0.0)
            {
                continue;
            }
            float3 radiance = light.color.rgb * atten;
            float shadow = spot_shadow(input.worldPosition, i, N, L);
            Lo += shadow * brdf(N, V, L, radiance, albedo, metalness, roughness, F0, f90);
        }
    }

    float3 ambient;
    if (ibl_enabled)
    {
        ambient = ibl_ambient(
            input.worldPosition, N, V, albedo, metalness, roughness, F0, f90, BAKED_LIGHTING_COORD(input), ibl_intensity);
    }
    else
    {
        // Flat ambient fallback when no environment is attached;
        // pure metals reflect nothing without one, so the ambient
        // diffuse fades out as metalness rises.
        ambient = scene_diffuse_irradiance(input.worldPosition, N, BAKED_LIGHTING_COORD(input), u_lights.ambient.rgb) *
                  albedo * (1.0 - metalness);
    }
    // The surface's own occlusion and the screen's both stand for what
    // hides the environment from the surface, so the stronger one applies
    // rather than their product. Direct light is never occluded here.
    ambient *= min(surface.occlusion, scene_ambient_occlusion(input.position, input.worldPosition));

    float3 color = ambient + Lo + surface.emissive;
#ifndef NO_FOG
    color = apply_fog(color, input.worldPosition, input.cameraPosition);
#endif
    return color;
}

#endif // AE_LIT_SHADING_HLSLI
