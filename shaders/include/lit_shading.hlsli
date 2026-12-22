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
// spot lights' atlas shadows), the specular lobe stretched along the
// anisotropy's direction where USE_ANISOTROPY and HAS_TANGENTS are set, its
// area lights, shadowed, through linearly
// transformed cosines (include/area_lights.hlsli), image-based ambient
// from the environment tables when one is attached, its diffuse light from the draw's lightmap
// where it has one (include/baked_lighting.hlsli), occluded by the
// surface's own occlusion or the screen's, the light that passes through
// it where USE_TRANSMISSION or USE_DIFFUSE_TRANSMISSION is set
// (include/transmission.hlsli), a sheen over the lit surface where
// USE_SHEEN is set, the diffuse light pre-integrated over the surface's
// curvature by its scattering profile where USE_SUBSURFACE is set
// (include/subsurface.hlsli), emissive, a clear coat over all of it where
// USE_CLEARCOAT is set, and, unless NO_FOG is set, the atmosphere's air and
// the scene's fog in front of the surface (include/aerial_perspective.hlsli).
//
// The includer declares the environment's maps before it includes this
// file, under the names ibl_ambient samples: irradianceMap (a TextureCube,
// the diffuse irradiance), prefilteredMap (a TextureCube, the prefiltered
// specular mip chain) and brdfLut (a Texture2D, the shading tables: the
// split-sum environment BRDF table and the two LTC tables side by side,
// rendering_engine/lighting/shading_tables.hpp), each with its
// SamplerState as <name>_sampler; resources or macros that read its own
// material's.
//
// A fragment stage compiled with AE_REDUCED_LIT is the reduced lit path's
// (rendering_engine::render_feature::full_lit_path), for a device whose
// stages reach WebGPU's default 16 sampled textures and 8 storage buffers.
// It reads none of the decals, the light functions and profiles, the
// ray-traced and screen-space reflections, the ray-traced shadow and the
// screen probes, each left out where its own include reads it, and
// estimates the atmosphere's air instead of reading its volume. Seven
// textures of the scene's group are left (the shadow map, the local lights'
// atlas, the transmittance map, the ambient occlusion, the probe atlas, the
// lightmaps and, for a transmissive surface, the scene colour's copy),
// beside the environment's three and the material's own.
#ifndef AE_LIT_SHADING_HLSLI
#define AE_LIT_SHADING_HLSLI

#include "include/bindings.hlsli"
#include "include/per_frame.hlsli"
#include "include/lights.hlsli"
#include "include/light_clusters.hlsli"
#include "include/decals.hlsli"
#include "include/shadows.hlsli"
#include "include/ray_traced_shadows.hlsli"
#include "include/aerial_perspective.hlsli"
#include "include/area_lights.hlsli"
#include "include/brdf.hlsli"
#include "include/ambient_occlusion.hlsli"
#include "include/baked_lighting.hlsli"
#include "include/local_reflections.hlsli"
#include "include/ray_traced_reflections.hlsli"
#include "include/screen_space_reflections.hlsli"
#include "include/subsurface.hlsli"
#include "include/lit_vertex.hlsli"
#include "include/transmission.hlsli"

// The anisotropic lobe needs the tangent frame, which the anisotropy's
// direction lies along; without it the lobe stays isotropic.
#if defined(USE_ANISOTROPY) && defined(HAS_TANGENTS)
#define AE_ANISOTROPIC
#endif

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
    // How much of a clear coat lies over it, 0 to 1 (KHR_materials_clearcoat's
    // clearcoatFactor), drawn only where USE_CLEARCOAT is set: a dielectric
    // layer of index 1.5 with its own perceptual roughness and unit
    // world-space normal, on the side being shaded.
    float clearcoat;
    float clearcoat_roughness;
    float3 clearcoat_normal;
    // The colour of a sheen over it, linear, black for none
    // (KHR_materials_sheen's sheenColorFactor), and its perceptual
    // roughness, drawn only where USE_SHEEN is set, on the shading normal.
    float3 sheen_color;
    float sheen_roughness;
    // How far the specular lobe stretches, 0 to 1 (KHR_materials_anisotropy's
    // strength), along the unit world-space direction it stretches along, in
    // the tangent plane; drawn only where AE_ANISOTROPIC is set.
    float anisotropy;
    float3 anisotropy_direction;
    // The scattering profile under it, drawn only where USE_SUBSURFACE is
    // set: the distance each channel scatters as a fraction of the
    // radius, and the radius, in world units, 0 for none.
    float3 subsurface_color;
    float subsurface_radius;
    // The profile's number in the profile table, which the screen-space
    // diffusion reads it by, 0 for none (include/subsurface.hlsli).
    float subsurface_profile;
    // The index of refraction of its dielectric part (KHR_materials_ior),
    // which bends the light that passes through it.
    float ior;
    // How much of the light its dielectric part does not reflect passes
    // through it, 0 to 1 (KHR_materials_transmission's transmissionFactor),
    // drawn only where USE_TRANSMISSION is set: the scene behind it,
    // refracted and blurred by its roughness, tinted by its albedo.
    float transmission;
    // The thickness of the volume under it in the mesh's units, 0 for a thin
    // wall, and the colour white light turns after crossing 1 /
    // inverse_attenuation_distance of it, an inverse distance of 0 absorbing
    // nothing (KHR_materials_volume), read only where USE_VOLUME is set.
    float thickness;
    float3 attenuation_color;
    float inverse_attenuation_distance;
    // How much of the light its dielectric part neither reflects nor
    // transmits passes through it diffusely, 0 to 1, and the colour of that
    // light (KHR_materials_diffuse_transmission), for thin surfaces lit from
    // behind (leaves, paper), drawn only where USE_DIFFUSE_TRANSMISSION is
    // set.
    float diffuse_transmission;
    float3 diffuse_transmission_color;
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

// The sheen's directional albedo at (N.V, perceptual sheen roughness), the
// third channel of the split-sum table's tile, read as shading_table_brdf
// reads the first two.
float shading_table_sheen(float nDotV, float roughness)
{
    float x = clamp(nDotV * AE_SHADING_TABLE_SIZE, 0.5, AE_SHADING_TABLE_SIZE - 0.5);
    return brdfLut.SampleLevel(brdfLut_sampler, float2(x / AE_SHADING_TABLE_WIDTH, roughness), 0.0).b;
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

// The environment's light along R for a surface of the given perceptual
// roughness: the prefiltered cube, the skybox mip chain, at the LOD the
// roughness selects, where the local reflection probes and then the
// screen-space reflections do not take over.
float3 ibl_reflection(float3 worldPosition, float3 R, float roughness)
{
    uint width;
    uint height;
    uint levels;
    prefilteredMap.GetDimensions(0, width, height, levels);
    float maxLod = float(levels - 1);
    float3 prefiltered = prefilteredMap.SampleLevel(prefilteredMap_sampler, R, roughness * maxLod).rgb;
    // The local reflection probes around the surface take over from the
    // environment where their boxes reach.
    prefiltered = local_reflections(worldPosition, R, roughness, prefiltered);
    // Where the reflections are ray traced (include/ray_traced_reflections.hlsli),
    // what the rays hit takes over from both below the roughness cutoff,
    // the probes and the environment keeping what they missed; elsewhere
    // what the reflection meets on screen takes over from both where the
    // trace through the previous frame finds it.
    float3 traced;
    float hit;
    float weight;
    if (ray_traced_reflection(worldPosition, roughness, traced, hit, weight))
    {
        float3 rayTraced = lerp(prefiltered, traced, hit);
        if (weight >= 1.0)
        {
            return rayTraced;
        }
        return lerp(screen_space_reflections(worldPosition, R, roughness, prefiltered), rayTraced, weight);
    }
    return screen_space_reflections(worldPosition, R, roughness, prefiltered);
}

// Image-based ambient: diffuse irradiance plus the environment's
// reflection along R (ibl_reflection) weighted by the split-sum
// environment BRDF, scaled by intensity.
float3 ibl_ambient(float3 worldPosition,
                   float3 N,
                   float3 V,
                   float3 R,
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

    float3 prefiltered = ibl_reflection(worldPosition, R, roughness);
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
    // The environment's reflection leaves along R.
    float3 R = reflect(-V, N);
#ifdef AE_ANISOTROPIC
    // The lobe stretches along the anisotropy's direction, held in the
    // plane of the shading normal the decals leave; a direction along the
    // normal leaves no direction in it, and the lobe isotropic.
    float anisotropy = surface.anisotropy;
    float3 anisotropyT = surface.anisotropy_direction - N * dot(N, surface.anisotropy_direction);
    float anisotropyLength2 = dot(anisotropyT, anisotropyT);
    if (anisotropyLength2 > 1e-8)
    {
        anisotropyT *= rsqrt(anisotropyLength2);
    }
    else
    {
        anisotropy = 0.0;
        anisotropyT = normalize(cross(N, abs(N.z) < 0.999 ? float3(0.0, 0.0, 1.0) : float3(1.0, 0.0, 0.0)));
    }
    float3 anisotropyB = cross(N, anisotropyT);
    R = reflect(-V, anisotropic_bent_normal(N, V, anisotropyB, anisotropy, roughness));
#endif

    // The light that passes through the dielectric part leaves its diffuse
    // reflection the rest: the specular transmission takes its share of the
    // light the surface does not reflect, and the diffuse transmission its
    // share of what remains (the glTF layering).
    float3 diffuseAlbedo = albedo;
#if defined(USE_TRANSMISSION) || defined(USE_DIFFUSE_TRANSMISSION)
    float3 transmittedLo = ((float3)(0.0));
#endif
#ifdef USE_TRANSMISSION
    float transmission = saturate(surface.transmission);
    diffuseAlbedo *= 1.0 - transmission;
#ifdef USE_VOLUME
    float3 transmissionRay = transmission_ray(N, V, max(surface.thickness, 0.0), surface.ior, input.modelScale);
#else
    float3 transmissionRay = ((float3)(0.0));
#endif
#else
    float transmission = 0.0;
#endif
#ifdef USE_DIFFUSE_TRANSMISSION
    float diffuseTransmission = saturate(surface.diffuse_transmission) * (1.0 - transmission);
    diffuseAlbedo *= 1.0 - saturate(surface.diffuse_transmission);
    // What the surface's Fresnel at the view's angle leaves of its
    // dielectric part, for the diffuse light it lets through.
    float3 diffuseTransmissionWeight = diffuseTransmission * surface.diffuse_transmission_color *
                                       (((float3)(1.0)) - fresnel_schlick(clamp(dot(N, V), 1e-4, 1.0), F0, f90)) *
                                       (1.0 - metalness);
#endif
#ifdef USE_CLEARCOAT
    // The clear coat keeps its own normal and roughness, which the decals
    // leave as they are, clamped and widened as the base's are.
    float3 Nc = surface.clearcoat_normal;
    float coatRoughness = specular_aa_roughness(Nc, clamp(surface.clearcoat_roughness, 0.04, 1.0));
    float coatNDotV = clamp(dot(Nc, V), 1e-4, 1.0);
    float3 coatLo = ((float3)(0.0));
#endif
#ifdef USE_SHEEN
    // The sheen lies on the shading normal, its roughness clamped as the
    // shading tables integrate its albedo.
    float3 sheenColor = surface.sheen_color;
    float sheenRoughness = clamp(surface.sheen_roughness, AE_SHEEN_MIN_ROUGHNESS, 1.0);
    float sheenAlbedo = shading_table_sheen(clamp(dot(N, V), 1e-4, 1.0), sheenRoughness);
    float3 sheenLo = ((float3)(0.0));
#endif
#ifdef USE_SUBSURFACE
    // The profile's spread of each channel over the surface's curvature,
    // read off the interpolated normal, which the normal map's detail
    // does not bend.
    float3 subsurfaceSpread = subsurface_spread(surface.subsurface_color,
                                                surface.subsurface_radius,
                                                subsurface_curvature(normalize(input.worldNormal), input.worldPosition));
    // While the screen-space diffusion runs for the profile, each light's
    // diffuse is the plain cosine, which the pass blurs, kept apart here
    // to hand it the diffuse alone.
    bool subsurfaceSplit = subsurface_split_active(surface.subsurface_profile);
    float3 subsurfaceLightDiffuse = ((float3)(0.0));
#endif

    for (int i = 0; i < u_lights.counts.x; ++i)
    {
        float3 L = normalize(-u_lights.directional[i].direction.xyz);
        // Through any coloured glass between the light and the surface.
        float3 radiance =
            directional_light_color(i, input.worldPosition) * directional_shadow_transmittance(input.worldPosition, i);
        float shadow = sun_shadow(input.position, input.worldPosition, i, N, L);
#ifdef AE_ANISOTROPIC
        Lo += shadow * brdf_anisotropic(
            N, V, L, radiance, diffuseAlbedo, metalness, roughness, F0, f90, anisotropyT, anisotropyB, anisotropy);
#else
        Lo += shadow * brdf(N, V, L, radiance, diffuseAlbedo, metalness, roughness, F0, f90);
#endif
#ifdef USE_TRANSMISSION
        transmittedLo += shadow * transmission * (1.0 - metalness) *
                         volume_attenuation(transmission_btdf(N, V, L, radiance, albedo, roughness, surface.ior, F0, f90),
                                            length(transmissionRay),
                                            surface.attenuation_color,
                                            surface.inverse_attenuation_distance);
#endif
#ifdef USE_DIFFUSE_TRANSMISSION
        transmittedLo += shadow * diffuseTransmissionWeight * diffuse_transmission_btdf(N, L, radiance, ((float3)(1.0)));
#endif
#ifdef USE_SUBSURFACE
        if (subsurfaceSplit)
        {
            subsurfaceLightDiffuse +=
                subsurface_light_diffuse(N, V, L, radiance, diffuseAlbedo, metalness, F0, f90, shadow);
        }
        else
        {
            Lo += subsurface_light_delta(
                N, V, L, radiance, diffuseAlbedo, metalness, F0, f90, shadow, subsurfaceSpread, surface.subsurface_color);
        }
#endif
#ifdef USE_SHEEN
        sheenLo += shadow * sheen_brdf(N, V, L, radiance, sheenColor, sheenRoughness);
#endif
#ifdef USE_CLEARCOAT
        coatLo += shadow * clearcoat_brdf(Nc, V, L, radiance, coatRoughness);
#endif
    }

    // The LTC cell of the surface, for the area lights: an anisotropic
    // lobe takes them as its isotropic lobe of the same roughness would.
    float4 ltcInverse = float4(1.0, 0.0, 0.0, 1.0);
    float2 ltcMagnitude = float2(1.0, 0.0);
    float nDotV = clamp(dot(N, V), 1e-4, 1.0);
    if (u_lights.counts.w > 0)
    {
        shading_table_ltc(roughness, nDotV, ltcInverse, ltcMagnitude);
    }
#ifdef USE_CLEARCOAT
    float4 coatLtcInverse = float4(1.0, 0.0, 0.0, 1.0);
    float2 coatLtcMagnitude = float2(1.0, 0.0);
    if (u_lights.counts.w > 0)
    {
        shading_table_ltc(coatRoughness, coatNDotV, coatLtcInverse, coatLtcMagnitude);
    }
#endif
    float3 areaKD = (((float3)(1.0)) - fresnel_schlick(nDotV, F0, f90)) * (1.0 - metalness);

    // The point, spot and area lights of this fragment's cluster, in
    // packed order: its point lights first, then its spot lights, then its
    // area lights.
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
            float3 L = toLight / max(dist, 0.0001);
            float atten = point_attenuation(light, L, dist);
            if (atten <= 0.0)
            {
                continue;
            }
            float3 radiance = local_light_color(light, L, false) * atten;
            float shadow = point_shadow(input.worldPosition, i, N, L);
#ifdef AE_ANISOTROPIC
            Lo += shadow * brdf_anisotropic(
                N, V, L, radiance, diffuseAlbedo, metalness, roughness, F0, f90, anisotropyT, anisotropyB, anisotropy);
#else
            Lo += shadow * brdf(N, V, L, radiance, diffuseAlbedo, metalness, roughness, F0, f90);
#endif
#ifdef USE_TRANSMISSION
            // The light reaches the volume's far side where the ray leaves.
            float3 transmittedL = normalize(toLight - transmissionRay);
            transmittedLo +=
                shadow * transmission * (1.0 - metalness) *
                volume_attenuation(
                    transmission_btdf(N, V, transmittedL, radiance, albedo, roughness, surface.ior, F0, f90),
                    length(transmissionRay),
                    surface.attenuation_color,
                    surface.inverse_attenuation_distance);
#endif
#ifdef USE_DIFFUSE_TRANSMISSION
            transmittedLo +=
                shadow * diffuseTransmissionWeight * diffuse_transmission_btdf(N, L, radiance, ((float3)(1.0)));
#endif
#ifdef USE_SUBSURFACE
            if (subsurfaceSplit)
            {
                subsurfaceLightDiffuse +=
                    subsurface_light_diffuse(N, V, L, radiance, diffuseAlbedo, metalness, F0, f90, shadow);
            }
            else
            {
                Lo += subsurface_light_delta(
                    N, V, L, radiance, diffuseAlbedo, metalness, F0, f90, shadow, subsurfaceSpread, surface.subsurface_color);
            }
#endif
#ifdef USE_SHEEN
            sheenLo += shadow * sheen_brdf(N, V, L, radiance, sheenColor, sheenRoughness);
#endif
#ifdef USE_CLEARCOAT
            coatLo += shadow * clearcoat_brdf(Nc, V, L, radiance, coatRoughness);
#endif
        }
        else if (index >= u_lights.counts.y + u_lights.counts.z)
        {
            float window = range_window(dist, light.attenuation.x);
            if (window <= 0.0)
            {
                continue;
            }
            AreaLightIntegrals area = area_light_integrals(
                input.worldPosition, N, V, light.position.xyz, light.direction, light.cone, ltcInverse, ltcMagnitude);
            float3 specular = F0 * area.specular.x + (f90 - F0) * area.specular.y;
            float shadow = area_shadow(input.worldPosition,
                                       index - u_lights.counts.y - u_lights.counts.z,
                                       N,
                                       toLight / max(dist, 0.0001));
            Lo += light.color.rgb * window * shadow * (areaKD * diffuseAlbedo * area.diffuse + specular);
#ifdef USE_SUBSURFACE
            if (subsurfaceSplit)
            {
                subsurfaceLightDiffuse += light.color.rgb * window * shadow * areaKD * diffuseAlbedo * area.diffuse;
            }
#endif
#ifdef USE_SHEEN
            // The sheen's lobe is broad: it takes the area light as a
            // diffuse surface of its directional albedo would.
            sheenLo += light.color.rgb * window * shadow * sheenColor * sheenAlbedo * area.diffuse;
#endif
#ifdef USE_CLEARCOAT
            AreaLightIntegrals coatArea = area_light_integrals(input.worldPosition,
                                                               Nc,
                                                               V,
                                                               light.position.xyz,
                                                               light.direction,
                                                               light.cone,
                                                               coatLtcInverse,
                                                               coatLtcMagnitude);
            float coatSpecular =
                AE_CLEARCOAT_F0 * coatArea.specular.x + (1.0 - AE_CLEARCOAT_F0) * coatArea.specular.y;
            coatLo += light.color.rgb * window * shadow * coatSpecular;
#endif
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
            float3 radiance = local_light_color(light, L, true) * atten;
            float shadow = spot_shadow(input.worldPosition, i, N, L);
#ifdef AE_ANISOTROPIC
            Lo += shadow * brdf_anisotropic(
                N, V, L, radiance, diffuseAlbedo, metalness, roughness, F0, f90, anisotropyT, anisotropyB, anisotropy);
#else
            Lo += shadow * brdf(N, V, L, radiance, diffuseAlbedo, metalness, roughness, F0, f90);
#endif
#ifdef USE_TRANSMISSION
            float3 transmittedL = normalize(toLight - transmissionRay);
            transmittedLo +=
                shadow * transmission * (1.0 - metalness) *
                volume_attenuation(
                    transmission_btdf(N, V, transmittedL, radiance, albedo, roughness, surface.ior, F0, f90),
                    length(transmissionRay),
                    surface.attenuation_color,
                    surface.inverse_attenuation_distance);
#endif
#ifdef USE_DIFFUSE_TRANSMISSION
            transmittedLo +=
                shadow * diffuseTransmissionWeight * diffuse_transmission_btdf(N, L, radiance, ((float3)(1.0)));
#endif
#ifdef USE_SUBSURFACE
            if (subsurfaceSplit)
            {
                subsurfaceLightDiffuse +=
                    subsurface_light_diffuse(N, V, L, radiance, diffuseAlbedo, metalness, F0, f90, shadow);
            }
            else
            {
                Lo += subsurface_light_delta(
                    N, V, L, radiance, diffuseAlbedo, metalness, F0, f90, shadow, subsurfaceSpread, surface.subsurface_color);
            }
#endif
#ifdef USE_SHEEN
            sheenLo += shadow * sheen_brdf(N, V, L, radiance, sheenColor, sheenRoughness);
#endif
#ifdef USE_CLEARCOAT
            coatLo += shadow * clearcoat_brdf(Nc, V, L, radiance, coatRoughness);
#endif
        }
    }

    float3 ambient;
#ifdef USE_SUBSURFACE
    // The ambient's diffuse share, kept apart for the split as each
    // light's is.
    float3 subsurfaceAmbientDiffuse = ((float3)(0.0));
#endif
#ifdef USE_CLEARCOAT
    float3 coatAmbient = ((float3)(0.0));
#endif
#ifdef USE_SHEEN
    // The sheen takes the ambient as a diffuse surface of its directional
    // albedo would, from the same irradiance as the surface's diffuse.
    float3 sheenAmbient;
#endif
    if (ibl_enabled)
    {
        ambient = ibl_ambient(input.worldPosition,
                              N,
                              V,
                              R,
                              diffuseAlbedo,
                              metalness,
                              roughness,
                              F0,
                              f90,
                              BAKED_LIGHTING_COORD(input),
                              ibl_intensity);
#ifdef USE_SUBSURFACE
        if (subsurfaceSplit)
        {
            float3 ambientKD = (1.0 - fresnel_schlick_roughness(max(dot(N, V), 0.0), F0, f90, roughness)) *
                               (1.0 - metalness);
            subsurfaceAmbientDiffuse = ambientKD * diffuseAlbedo * ibl_intensity *
                                       scene_diffuse_irradiance(input.worldPosition,
                                                                N,
                                                                BAKED_LIGHTING_COORD(input),
                                                                irradianceMap.Sample(irradianceMap_sampler, N).rgb);
        }
#endif
#ifdef USE_DIFFUSE_TRANSMISSION
        // The environment behind the surface, through it.
        ambient += diffuseTransmissionWeight *
                   scene_diffuse_irradiance(input.worldPosition,
                                            -N,
                                            BAKED_LIGHTING_COORD(input),
                                            irradianceMap.Sample(irradianceMap_sampler, -N).rgb) *
                   ibl_intensity;
#endif
#ifdef USE_SHEEN
        sheenAmbient = scene_diffuse_irradiance(input.worldPosition,
                                                N,
                                                BAKED_LIGHTING_COORD(input),
                                                irradianceMap.Sample(irradianceMap_sampler, N).rgb) *
                       sheenColor * sheenAlbedo * ibl_intensity;
#endif
#ifdef USE_CLEARCOAT
        float2 coatEnvBrdf = shading_table_brdf(coatNDotV, coatRoughness);
        coatAmbient = ibl_reflection(input.worldPosition, reflect(-V, Nc), coatRoughness) *
                      (AE_CLEARCOAT_F0 * coatEnvBrdf.x + coatEnvBrdf.y) * ibl_intensity;
#endif
    }
    else
    {
        // Flat ambient fallback when no environment is attached;
        // pure metals reflect nothing without one, so the ambient
        // diffuse fades out as metalness rises.
        float3 flatIrradiance =
            scene_diffuse_irradiance(input.worldPosition, N, BAKED_LIGHTING_COORD(input), u_lights.ambient.rgb);
        ambient = flatIrradiance * diffuseAlbedo * (1.0 - metalness);
#ifdef USE_SUBSURFACE
        subsurfaceAmbientDiffuse = ambient;
#endif
#ifdef USE_DIFFUSE_TRANSMISSION
        ambient += diffuseTransmissionWeight * scene_diffuse_irradiance(input.worldPosition,
                                                                        -N,
                                                                        BAKED_LIGHTING_COORD(input),
                                                                        u_lights.ambient.rgb);
#endif
#ifdef USE_SHEEN
        sheenAmbient = flatIrradiance * sheenColor * sheenAlbedo;
#endif
    }
#ifdef USE_TRANSMISSION
    // The opaque scene behind the surface, refracted through it: what its
    // specular does not reflect at the view's angle passes, tinted by its
    // albedo. It is light the surface lets through, not ambient light, so
    // no occlusion darkens it.
    float2 transmissionBrdf = shading_table_brdf(clamp(dot(N, V), 1e-4, 1.0), roughness);
    float3 transmissionSpecular = F0 * transmissionBrdf.x + f90 * transmissionBrdf.y;
    transmittedLo += transmission * (1.0 - metalness) * (((float3)(1.0)) - transmissionSpecular) * albedo *
                     transmission_scene_light(input.worldPosition,
                                              transmissionRay,
                                              roughness,
                                              surface.ior,
                                              surface.attenuation_color,
                                              surface.inverse_attenuation_distance);
#endif
#if defined(USE_TRANSMISSION) || defined(USE_DIFFUSE_TRANSMISSION)
    Lo += transmittedLo;
#endif
#ifdef USE_SHEEN
    // What the sheen reflects at the view's angle no longer reaches the
    // surface below, nor leaves it (the glTF albedo scaling, at the view's
    // angle for every light).
    float sheenScaling = 1.0 - max(sheenColor.r, max(sheenColor.g, sheenColor.b)) * sheenAlbedo;
    Lo = Lo * sheenScaling + sheenLo;
    ambient = ambient * sheenScaling + sheenAmbient;
#endif
    // The surface's own occlusion and the screen's both stand for what
    // hides the environment from the surface, so the stronger one applies
    // rather than their product. Direct light is never occluded here.
    float occlusion = min(surface.occlusion, scene_ambient_occlusion(input.position, input.worldPosition));
    ambient *= occlusion;

    float3 color = ambient + Lo + surface.emissive;
#ifdef USE_CLEARCOAT
    // What the coat reflects at the view's angle no longer reaches the
    // surface below, nor leaves it (the glTF layering of the clear coat
    // over the whole of the base, its emission included).
    float coatFresnel = fresnel_schlick(coatNDotV, ((float3)(AE_CLEARCOAT_F0)), 1.0).x;
    color = color * (1.0 - surface.clearcoat * coatFresnel) +
            surface.clearcoat * (coatLo + coatAmbient * occlusion);
#endif
#ifdef USE_SUBSURFACE
    // The diffuse share of the colour, scaled as the colour was: under the
    // sheen, occluded as the ambient, under the clear coat and seen through
    // the air and the fog.
    float3 subsurfaceDiffuse = subsurfaceLightDiffuse + subsurfaceAmbientDiffuse * occlusion;
#ifdef USE_SHEEN
    subsurfaceDiffuse *= sheenScaling;
#endif
#ifdef USE_CLEARCOAT
    subsurfaceDiffuse *= 1.0 - surface.clearcoat * coatFresnel;
#endif
#ifndef NO_FOG
    // The air and the fog blend the colour toward their own linearly: what
    // they leave of the diffuse is the diffuse through them less black
    // through them.
    subsurfaceDiffuse = apply_air_and_fog(subsurfaceDiffuse, input.worldPosition, input.cameraPosition) -
                        apply_air_and_fog(((float3)(0.0)), input.worldPosition, input.cameraPosition);
#endif
    ae_subsurface_split = subsurfaceSplit;
    ae_subsurface_diffuse = subsurfaceDiffuse;
#endif
#ifndef NO_FOG
    color = apply_air_and_fog(color, input.worldPosition, input.cameraPosition);
#endif
    return color;
}

#endif // AE_LIT_SHADING_HLSLI
