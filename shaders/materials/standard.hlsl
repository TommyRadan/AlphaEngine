// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// PBR metal/roughness surface: the base colour, metalness, roughness,
// occlusion, shading normal and emissive of the material's parameters and
// maps, lit by the lighting the material graphs share
// (include/lit_shading.hlsli: decals, direct lights with their shadows,
// image-based ambient from the environment tables when one is attached,
// the draw's lightmap where it has one, ambient occlusion, emissive, and the
// atmosphere's air and the fog in front of the surface) over the vertex stage
// they share (include/lit_vertex.hlsli).
// The per-frame, lights, shadow, fog, baked lighting and BRDF code is
// shared with phong_material through the includes.
//
// Which maps are sampled is decided at compile time by the keywords
// standard_material's template injects as defines:
//   USE_ALBEDO_MAP     base colour (and alpha) from albedoMap
//   USE_NORMAL_MAP     tangent-space normal from normalMap (needs
//                      HAS_TANGENTS, else ignored)
//   USE_METALLIC_MAP   metalness from metalnessMap.r
//   USE_ROUGHNESS_MAP  roughness from roughnessMap.r
//   USE_OCCLUSION_MAP  ambient occlusion from occlusionMap.r (overrides
//                      the packed map's R when both are set)
//   USE_ORM_MAP        roughness / metallic from one packed map (R
//                      occlusion, G roughness, B metallic, the glTF
//                      convention) bound at the metalness slot; replaces
//                      USE_METALLIC_MAP / USE_ROUGHNESS_MAP and supplies
//                      occlusion from R unless USE_OCCLUSION_MAP is set
//   USE_EMISSIVE_MAP   emissive from emissiveMap
//   USE_SPECULAR_MAP   the specular factor scaled by specularMap.a
//                      (KHR_materials_specular's specularTexture)
//   USE_SPECULAR_COLOR_MAP
//                      the specular colour scaled by specularColorMap.rgb
//                      (its specularColorTexture)
//   USE_CLEARCOAT      a clear coat over the surface, of the material's
//                      clear coat factor and roughness
//                      (KHR_materials_clearcoat), its normal the
//                      interpolated one unless its normal map is read
//   USE_CLEARCOAT_MAP  the clear coat factor scaled by clearcoatMap.r
//                      (its clearcoatTexture), with USE_CLEARCOAT
//   USE_CLEARCOAT_ROUGHNESS_MAP
//                      the clear coat roughness scaled by
//                      clearcoatRoughnessMap.g (its
//                      clearcoatRoughnessTexture), with USE_CLEARCOAT
//   USE_CLEARCOAT_NORMAL_MAP
//                      the clear coat's tangent-space normal from
//                      clearcoatNormalMap (its clearcoatNormalTexture),
//                      with USE_CLEARCOAT; needs HAS_TANGENTS, else
//                      ignored
//   USE_SHEEN          a sheen over the surface, of the material's sheen
//                      colour and roughness (KHR_materials_sheen)
//   USE_SHEEN_COLOR_MAP
//                      the sheen colour scaled by sheenColorMap.rgb (its
//                      sheenColorTexture), with USE_SHEEN
//   USE_SHEEN_ROUGHNESS_MAP
//                      the sheen roughness scaled by sheenRoughnessMap.a
//                      (its sheenRoughnessTexture), with USE_SHEEN
//   USE_ANISOTROPY     the specular lobe stretched along a direction in
//                      the tangent plane, of the material's anisotropy
//                      strength and rotation (KHR_materials_anisotropy);
//                      needs HAS_TANGENTS, else ignored
//   USE_ANISOTROPY_MAP the anisotropy's direction turned by
//                      anisotropyMap.rg (from [0, 1] to [-1, 1]) and its
//                      strength scaled by anisotropyMap.b (its
//                      anisotropyTexture), with USE_ANISOTROPY
//   USE_SUBSURFACE     each light's diffuse term pre-integrated over the
//                      surface's curvature by the material's scattering
//                      profile, or, while the screen-space diffusion
//                      runs, its diffuse and its other light written
//                      apart on a checkerboard for the diffusion to blur
//                      (include/subsurface.hlsli)
//   USE_TRANSMISSION   light through the surface, of the material's
//                      transmission factor (KHR_materials_transmission),
//                      read from the copy of the opaque scene colour
//   USE_TRANSMISSION_MAP
//                      the transmission factor scaled by
//                      transmissionMap.r (its transmissionTexture), with
//                      USE_TRANSMISSION
//   USE_VOLUME         the transmitted light refracted through a volume of
//                      the material's thickness and attenuated by its
//                      attenuation colour and distance
//                      (KHR_materials_volume), with USE_TRANSMISSION
//   USE_THICKNESS_MAP  the thickness scaled by thicknessMap.g (its
//                      thicknessTexture), with USE_VOLUME
//   USE_DIFFUSE_TRANSMISSION
//                      diffuse light through a thin surface lit from
//                      behind, of the material's diffuse transmission
//                      factor and colour
//                      (KHR_materials_diffuse_transmission)
//   USE_DIFFUSE_TRANSMISSION_MAP
//                      the diffuse transmission factor scaled by
//                      diffuseTransmissionMap.a (its
//                      diffuseTransmissionTexture), with
//                      USE_DIFFUSE_TRANSMISSION
//   USE_DIFFUSE_TRANSMISSION_COLOR_MAP
//                      the diffuse transmission colour scaled by
//                      diffuseTransmissionColorMap.rgb (its
//                      diffuseTransmissionColorTexture), with
//                      USE_DIFFUSE_TRANSMISSION
//   HAS_TANGENTS       the vertex stage forwards a tangent frame
//   SKINNED            the joint indices (location 4) and weights (5) of
//                      the skinned record move the vertex by the draw's
//                      joint palette (include/per_draw.hlsli) before the
//                      model matrix
//   INSTANCED          each instance's model matrix (locations 6-9) and
//                      tint (10) come from the per-instance stream and
//                      place the vertex instead of the draw's
//   WIREFRAME          unlit base colour, for the line-rasterized view
//   NO_FOG             skip the air and the fog (the material's fog flag
//                      is off); the default variant is seen through both
//   ALPHA_TEST         discard where the surface alpha falls below the
//                      cutoff (iblParams.z) and write the rest opaque
//   ORDER_INDEPENDENT  write the order-independent transparency targets
//                      in place of the scene colour
//                      (include/order_independent.hlsli)
// A variant without a keyword carries no sampling code for that map.

// On the reduced lit path (AE_REDUCED_LIT, include/lit_shading.hlsli) the
// stage has room for 7 maps beside the scene's and the environment's, 6
// when the surface refracts the copy of the scene. A material of more keeps
// the factors of its glTF extensions and leaves out their maps.
#if defined(AE_REDUCED_LIT) && !defined(AE_MATERIAL_BY_INDEX)
#if defined(USE_ALBEDO_MAP) + defined(USE_NORMAL_MAP) + defined(USE_METALLIC_MAP) + defined(USE_ROUGHNESS_MAP) + \
        defined(USE_ORM_MAP) + defined(USE_OCCLUSION_MAP) + defined(USE_EMISSIVE_MAP) + defined(USE_SPECULAR_MAP) + \
        defined(USE_SPECULAR_COLOR_MAP) + defined(USE_CLEARCOAT_MAP) + defined(USE_CLEARCOAT_ROUGHNESS_MAP) + \
        defined(USE_CLEARCOAT_NORMAL_MAP) + defined(USE_SHEEN_COLOR_MAP) + defined(USE_SHEEN_ROUGHNESS_MAP) + \
        defined(USE_ANISOTROPY_MAP) + defined(USE_TRANSMISSION_MAP) + defined(USE_THICKNESS_MAP) + \
        defined(USE_DIFFUSE_TRANSMISSION_MAP) + defined(USE_DIFFUSE_TRANSMISSION_COLOR_MAP) + \
        defined(USE_TRANSMISSION) > 7
#undef USE_SPECULAR_MAP
#undef USE_SPECULAR_COLOR_MAP
#undef USE_CLEARCOAT_MAP
#undef USE_CLEARCOAT_ROUGHNESS_MAP
#undef USE_CLEARCOAT_NORMAL_MAP
#undef USE_SHEEN_COLOR_MAP
#undef USE_SHEEN_ROUGHNESS_MAP
#undef USE_ANISOTROPY_MAP
#undef USE_TRANSMISSION_MAP
#undef USE_THICKNESS_MAP
#undef USE_DIFFUSE_TRANSMISSION_MAP
#undef USE_DIFFUSE_TRANSMISSION_COLOR_MAP
#endif
#endif

#include "include/bindings.hlsli"
#include "include/lit_vertex.hlsli"
#include "include/order_independent.hlsli"
#ifdef AE_MATERIAL_BY_INDEX
#include "include/bindless.hlsli"
#endif

#if defined(HAS_TANGENTS) && defined(USE_NORMAL_MAP)
#define NORMAL_MAPPED
#endif
#if defined(HAS_TANGENTS) && defined(USE_CLEARCOAT_NORMAL_MAP)
#define CLEARCOAT_NORMAL_MAPPED
#endif

vertex_output vs_main(vertex_input input)
{
    return lit_vertex(input);
}

#ifdef AE_MATERIAL_BY_INDEX
// The template draws by index (materials/material_template.hpp): every
// instance's params and the bindless slots of its maps sit in one table,
// at the draw's material slot (standard_material.cpp, standard_record).
// Draws of different instances can share one indirect call, so every index
// read from the record is non-uniform.

struct StandardRecord
{
    float4 baseColor;
    float4 emissive;
    float4 params;
    float4 iblParams;
    float4 specular;
    float4 clearcoat;
    float4 sheen;
    float4 anisotropy;
    float4 subsurface;
    float4 transmission;
    float4 attenuation;
    float4 diffuseTransmission;
    // A texture (even) and a sampler (odd) index per map, in the order
    // albedo, normal, metalness / ORM, roughness, emissive, occlusion,
    // irradiance, prefiltered, BRDF table, specular, specular colour,
    // clear coat, clear coat roughness, clear coat normal, sheen colour,
    // sheen roughness, anisotropy, an unused pair, transmission, thickness,
    // diffuse transmission, diffuse transmission colour.
    uint4 maps[11];
};

[[vk::binding(BINDING_MATERIAL_RECORDS, 2)]] StructuredBuffer<StandardRecord> u_records;

// The fragment's material slot, set first thing by the fragment stage.
static uint material_slot;

#define u_material (u_records[material_slot])

uint map_index(uint component)
{
    return u_material.maps[component / 4u][component % 4u];
}

#define record_texture_2d(map) bindless_textures_2d[NonUniformResourceIndex(map_index(2u * (map)))]
#define record_texture_cube(map) bindless_textures_cube[NonUniformResourceIndex(map_index(2u * (map)))]
#define record_sampler(map) bindless_samplers[NonUniformResourceIndex(map_index(2u * (map) + 1u))]

#define albedoMap record_texture_2d(0u)
#define albedoMap_sampler record_sampler(0u)
#define normalMap record_texture_2d(1u)
#define normalMap_sampler record_sampler(1u)
#define metalnessMap record_texture_2d(2u)
#define metalnessMap_sampler record_sampler(2u)
#define roughnessMap record_texture_2d(3u)
#define roughnessMap_sampler record_sampler(3u)
#define emissiveMap record_texture_2d(4u)
#define emissiveMap_sampler record_sampler(4u)
#define occlusionMap record_texture_2d(5u)
#define occlusionMap_sampler record_sampler(5u)
#define irradianceMap record_texture_cube(6u)
#define irradianceMap_sampler record_sampler(6u)
#define prefilteredMap record_texture_cube(7u)
#define prefilteredMap_sampler record_sampler(7u)
#define brdfLut record_texture_2d(8u)
#define brdfLut_sampler record_sampler(8u)
#define specularMap record_texture_2d(9u)
#define specularMap_sampler record_sampler(9u)
#define specularColorMap record_texture_2d(10u)
#define specularColorMap_sampler record_sampler(10u)
#define clearcoatMap record_texture_2d(11u)
#define clearcoatMap_sampler record_sampler(11u)
#define clearcoatRoughnessMap record_texture_2d(12u)
#define clearcoatRoughnessMap_sampler record_sampler(12u)
#define clearcoatNormalMap record_texture_2d(13u)
#define clearcoatNormalMap_sampler record_sampler(13u)
#define sheenColorMap record_texture_2d(14u)
#define sheenColorMap_sampler record_sampler(14u)
#define sheenRoughnessMap record_texture_2d(15u)
#define sheenRoughnessMap_sampler record_sampler(15u)
#define anisotropyMap record_texture_2d(16u)
#define anisotropyMap_sampler record_sampler(16u)
#define transmissionMap record_texture_2d(18u)
#define transmissionMap_sampler record_sampler(18u)
#define thicknessMap record_texture_2d(19u)
#define thicknessMap_sampler record_sampler(19u)
#define diffuseTransmissionMap record_texture_2d(20u)
#define diffuseTransmissionMap_sampler record_sampler(20u)
#define diffuseTransmissionColorMap record_texture_2d(21u)
#define diffuseTransmissionColorMap_sampler record_sampler(21u)
#else
// A constant buffer, twelve float4 rows, 192 bytes
// (standard_material::material_ubo_size).
struct Material
{
    float4 baseColor;
    float4 emissive;  // rgb colour, a intensity
    float4 params;    // x metalness, y roughness, z opacity, w occlusion strength
    float4 iblParams; // x enabled, y intensity, z alpha cutoff (ALPHA_TEST), w dielectric F0 from the ior
    float4 specular;  // rgb specular colour (linear), a specular factor
    float4 clearcoat; // x clear coat factor, y clear coat roughness
    float4 sheen;     // rgb sheen colour (linear), a sheen roughness
    float4 anisotropy; // x anisotropy strength, y and z the cosine and sine of its rotation, w scattering profile
    float4 subsurface; // rgb scattering colour, a scattering radius (world units)
    // x transmission factor, y thickness, z inverse attenuation distance
    // (0 for none), w index of refraction
    float4 transmission;
    float4 attenuation;         // rgb attenuation colour (linear)
    float4 diffuseTransmission; // rgb diffuse transmission colour (linear), a its factor
};

[[vk::binding(BINDING_MATERIAL_PARAMS, 2)]] ConstantBuffer<Material> u_material;

#define MATERIAL_MAP(type, name, slot) \
    [[vk::binding(slot, 2)]] type name; \
    [[vk::binding(slot + BINDING_SAMPLER_OFFSET, 2)]] SamplerState name##_sampler

// Every map slot is declared so the per-material layout is the same for
// every variant; a variant only samples the ones its keywords name.
MATERIAL_MAP(Texture2D, albedoMap, BINDING_MATERIAL_ALBEDO_MAP);
MATERIAL_MAP(Texture2D, normalMap, BINDING_MATERIAL_NORMAL_MAP);
// The metalness slot also carries the packed ORM map (USE_ORM_MAP).
MATERIAL_MAP(Texture2D, metalnessMap, BINDING_MATERIAL_METALNESS_MAP);
MATERIAL_MAP(Texture2D, roughnessMap, BINDING_MATERIAL_ROUGHNESS_MAP);
MATERIAL_MAP(Texture2D, emissiveMap, BINDING_MATERIAL_EMISSIVE_MAP);
MATERIAL_MAP(Texture2D, occlusionMap, BINDING_MATERIAL_OCCLUSION_MAP);

// Image-based lighting: the diffuse irradiance cube, the
// prefiltered specular cube (the skybox mip chain), and the
// split-sum environment BRDF table. Sampled only when
// u_material.iblParams.x is set.
MATERIAL_MAP(TextureCube, irradianceMap, BINDING_MATERIAL_IRRADIANCE_MAP);
MATERIAL_MAP(TextureCube, prefilteredMap, BINDING_MATERIAL_PREFILTERED_MAP);
MATERIAL_MAP(Texture2D, brdfLut, BINDING_MATERIAL_BRDF_LUT);

// The glTF extension maps (standard_material.hpp): one sampler for all of
// them, at the first extension slot's sampler binding, which holds the
// sampler of the first extension map the material binds.
[[vk::binding(BINDING_MATERIAL_SPECULAR_MAP, 2)]] Texture2D specularMap;
[[vk::binding(BINDING_MATERIAL_SPECULAR_MAP + BINDING_SAMPLER_OFFSET, 2)]] SamplerState extensionMap_sampler;
[[vk::binding(BINDING_MATERIAL_SPECULAR_COLOR_MAP, 2)]] Texture2D specularColorMap;
[[vk::binding(BINDING_MATERIAL_CLEARCOAT_MAP, 2)]] Texture2D clearcoatMap;
[[vk::binding(BINDING_MATERIAL_CLEARCOAT_ROUGHNESS_MAP, 2)]] Texture2D clearcoatRoughnessMap;
[[vk::binding(BINDING_MATERIAL_CLEARCOAT_NORMAL_MAP, 2)]] Texture2D clearcoatNormalMap;
[[vk::binding(BINDING_MATERIAL_SHEEN_COLOR_MAP, 2)]] Texture2D sheenColorMap;
[[vk::binding(BINDING_MATERIAL_SHEEN_ROUGHNESS_MAP, 2)]] Texture2D sheenRoughnessMap;
[[vk::binding(BINDING_MATERIAL_ANISOTROPY_MAP, 2)]] Texture2D anisotropyMap;
[[vk::binding(BINDING_MATERIAL_TRANSMISSION_MAP, 2)]] Texture2D transmissionMap;
[[vk::binding(BINDING_MATERIAL_THICKNESS_MAP, 2)]] Texture2D thicknessMap;
[[vk::binding(BINDING_MATERIAL_DIFFUSE_TRANSMISSION_MAP, 2)]] Texture2D diffuseTransmissionMap;
[[vk::binding(BINDING_MATERIAL_DIFFUSE_TRANSMISSION_COLOR_MAP, 2)]] Texture2D diffuseTransmissionColorMap;
#define specularMap_sampler extensionMap_sampler
#define specularColorMap_sampler extensionMap_sampler
#define clearcoatMap_sampler extensionMap_sampler
#define clearcoatRoughnessMap_sampler extensionMap_sampler
#define clearcoatNormalMap_sampler extensionMap_sampler
#define sheenColorMap_sampler extensionMap_sampler
#define sheenRoughnessMap_sampler extensionMap_sampler
#define anisotropyMap_sampler extensionMap_sampler
#define transmissionMap_sampler extensionMap_sampler
#define thicknessMap_sampler extensionMap_sampler
#define diffuseTransmissionMap_sampler extensionMap_sampler
#define diffuseTransmissionColorMap_sampler extensionMap_sampler
#endif

// The maps above are the environment's lit_shading reads (irradianceMap,
// prefilteredMap, brdfLut), so it comes after them.
#include "include/lit_shading.hlsli"
#include "include/surface_target.hlsli"

float3 shading_normal(vertex_output input, bool front_facing)
{
    float3 N = normalize(input.worldNormal);
#ifdef NORMAL_MAPPED
    float3 sampled = normalMap.Sample(normalMap_sampler, input.texCoord).xyz * 2.0 - 1.0;
    N = perturb_normal(N, input.worldTangent, sampled);
#endif
    // Only a double-sided material (no culling) draws back faces: they
    // shade as the other side of the surface, with the normal reversed.
    return front_facing ? N : -N;
}

ae_fragment_output ps_main(vertex_output input, bool front_facing : SV_IsFrontFace) AE_FRAGMENT_TARGET
{
#ifdef AE_MATERIAL_BY_INDEX
    material_slot = input.ae_material_slot_varying;
#endif
#ifdef INSTANCED
    float3 albedo = u_material.baseColor.rgb * input.tint.rgb;
    float alpha = u_material.baseColor.a * input.tint.a * u_material.params.z;
#else
    float3 albedo = u_material.baseColor.rgb;
    float alpha = u_material.baseColor.a * u_material.params.z;
#endif
#ifdef USE_ALBEDO_MAP
    float4 albedoSample = albedoMap.Sample(albedoMap_sampler, input.texCoord);
    albedo *= albedoSample.rgb;
    alpha *= albedoSample.a;
#endif
#ifdef ALPHA_TEST
    // Cut out: what passes the cutoff is fully opaque (glTF MASK). The
    // discard itself waits for the end of the shader, so every implicit-
    // derivative texture lookup and the dFdx / dFdy of the specular
    // anti-aliasing run with the whole quad still active.
    bool cutOut = alpha < u_material.iblParams.z;
    alpha = 1.0;
#endif

#ifdef WIREFRAME
    // Edges read best flat: the tint alone, no lighting or fog.
#ifdef ALPHA_TEST
    if (cutOut)
    {
        discard;
    }
#endif
    return ae_fragment_result(float4(albedo, alpha), input.position);
#endif

    float metalness = u_material.params.x;
    float roughness = u_material.params.y;
    float occlusion = 1.0;
#ifdef USE_ORM_MAP
    // The packed map rides the metalness slot: G roughness, B metallic,
    // and R occlusion unless a separate occlusion map overrides it below.
    float3 orm = metalnessMap.Sample(metalnessMap_sampler, input.texCoord).rgb;
    roughness *= orm.g;
    metalness *= orm.b;
    occlusion = orm.r;
#else
#ifdef USE_METALLIC_MAP
    metalness *= metalnessMap.Sample(metalnessMap_sampler, input.texCoord).r;
#endif
#ifdef USE_ROUGHNESS_MAP
    roughness *= roughnessMap.Sample(roughnessMap_sampler, input.texCoord).r;
#endif
#endif
#ifdef USE_OCCLUSION_MAP
    occlusion = occlusionMap.Sample(occlusionMap_sampler, input.texCoord).r;
#endif
    // Occlusion strength (glTF occlusionTexture.strength): 0 ignores
    // the map, 1 applies it fully. Only the ambient term is occluded.
    occlusion = lerp(1.0, occlusion, u_material.params.w);
#ifdef AE_SURFACE_PREPASS
    // The depth pre-pass's surface target: the shading normal and the
    // roughness alone, no lighting (include/surface_target.hlsli).
#ifdef ALPHA_TEST
    if (cutOut)
    {
        discard;
    }
#endif
    return surface_target_texel(shading_normal(input, front_facing), roughness);
#endif
#ifdef AE_SURFACE_CAPTURE
    // The surface cache's capture of a card: the albedo, the shading normal
    // and the emission, no lighting (include/order_independent.hlsli).
#ifdef ALPHA_TEST
    if (cutOut)
    {
        discard;
    }
#endif
    float3 capturedEmission = u_material.emissive.rgb * u_material.emissive.a;
#ifdef USE_EMISSIVE_MAP
    capturedEmission *= emissiveMap.Sample(emissiveMap_sampler, input.texCoord).rgb;
#endif
    return ae_surface_capture_result(albedo, shading_normal(input, front_facing), capturedEmission, input.position);
#endif

    lit_surface surface;
    surface.albedo = albedo;
    surface.metalness = metalness;
    surface.roughness = roughness;
    surface.occlusion = occlusion;
    surface.normal = shading_normal(input, front_facing);
    surface.emissive = u_material.emissive.rgb * u_material.emissive.a;
    // KHR_materials_specular over KHR_materials_ior: the index's F0 tinted
    // by the specular colour, at most 1, and the specular factor.
    float3 specularColor = u_material.specular.rgb;
    float specularWeight = u_material.specular.a;
#ifdef USE_SPECULAR_COLOR_MAP
    specularColor *= specularColorMap.Sample(specularColorMap_sampler, input.texCoord).rgb;
#endif
#ifdef USE_SPECULAR_MAP
    specularWeight *= specularMap.Sample(specularMap_sampler, input.texCoord).a;
#endif
    surface.dielectric_f0 = min(u_material.iblParams.w * specularColor, ((float3)(1.0)));
    surface.specular_weight = specularWeight;
    // KHR_materials_clearcoat: the layer lies on the interpolated normal,
    // or its own normal map's, on the side being shaded.
    float3 clearcoatNormal = normalize(input.worldNormal);
    surface.clearcoat = u_material.clearcoat.x;
    surface.clearcoat_roughness = u_material.clearcoat.y;
#ifdef USE_CLEARCOAT
#ifdef USE_CLEARCOAT_MAP
    surface.clearcoat *= clearcoatMap.Sample(clearcoatMap_sampler, input.texCoord).r;
#endif
#ifdef USE_CLEARCOAT_ROUGHNESS_MAP
    surface.clearcoat_roughness *= clearcoatRoughnessMap.Sample(clearcoatRoughnessMap_sampler, input.texCoord).g;
#endif
#ifdef CLEARCOAT_NORMAL_MAPPED
    float3 clearcoatSampled = clearcoatNormalMap.Sample(clearcoatNormalMap_sampler, input.texCoord).xyz * 2.0 - 1.0;
    clearcoatNormal = perturb_normal(clearcoatNormal, input.worldTangent, clearcoatSampled);
#endif
#endif
    surface.clearcoat_normal = front_facing ? clearcoatNormal : -clearcoatNormal;
    // KHR_materials_sheen.
    surface.sheen_color = u_material.sheen.rgb;
    surface.sheen_roughness = u_material.sheen.a;
#ifdef USE_SHEEN
#ifdef USE_SHEEN_COLOR_MAP
    surface.sheen_color *= sheenColorMap.Sample(sheenColorMap_sampler, input.texCoord).rgb;
#endif
#ifdef USE_SHEEN_ROUGHNESS_MAP
    surface.sheen_roughness *= sheenRoughnessMap.Sample(sheenRoughnessMap_sampler, input.texCoord).a;
#endif
#endif
    // KHR_materials_anisotropy: the direction is the rotation's turn of
    // the tangent, in the tangent frame.
    surface.anisotropy = u_material.anisotropy.x;
    surface.anisotropy_direction = ((float3)(0.0));
#if defined(USE_ANISOTROPY) && defined(HAS_TANGENTS)
    float2 anisotropyDirection = u_material.anisotropy.yz;
#ifdef USE_ANISOTROPY_MAP
    // The map's direction, turned by the rotation; its B scales the
    // strength.
    float3 anisotropySampled = anisotropyMap.Sample(anisotropyMap_sampler, input.texCoord).rgb;
    float2 anisotropyMapped = anisotropySampled.rg * 2.0 - 1.0;
    anisotropyDirection =
        float2(anisotropyDirection.x * anisotropyMapped.x - anisotropyDirection.y * anisotropyMapped.y,
               anisotropyDirection.y * anisotropyMapped.x + anisotropyDirection.x * anisotropyMapped.y);
    surface.anisotropy *= anisotropySampled.b;
#endif
    float3 anisotropyNormal = normalize(input.worldNormal);
    float3 anisotropyTangent =
        normalize(input.worldTangent.xyz - anisotropyNormal * dot(anisotropyNormal, input.worldTangent.xyz));
    float3 anisotropyBitangent = cross(anisotropyNormal, anisotropyTangent) * input.worldTangent.w;
    surface.anisotropy_direction =
        anisotropyTangent * anisotropyDirection.x + anisotropyBitangent * anisotropyDirection.y;
#endif
    // The scattering profile.
    surface.subsurface_color = u_material.subsurface.rgb;
    surface.subsurface_radius = u_material.subsurface.a;
    surface.subsurface_profile = u_material.anisotropy.w;
    // KHR_materials_transmission, KHR_materials_volume and
    // KHR_materials_diffuse_transmission.
    surface.ior = u_material.transmission.w;
    surface.transmission = u_material.transmission.x;
    surface.thickness = u_material.transmission.y;
    surface.attenuation_color = u_material.attenuation.rgb;
    surface.inverse_attenuation_distance = u_material.transmission.z;
    surface.diffuse_transmission = u_material.diffuseTransmission.a;
    surface.diffuse_transmission_color = u_material.diffuseTransmission.rgb;
#ifdef USE_TRANSMISSION
#ifdef USE_TRANSMISSION_MAP
    surface.transmission *= transmissionMap.Sample(transmissionMap_sampler, input.texCoord).r;
#endif
#if defined(USE_VOLUME) && defined(USE_THICKNESS_MAP)
    surface.thickness *= thicknessMap.Sample(thicknessMap_sampler, input.texCoord).g;
#endif
#endif
#ifdef USE_DIFFUSE_TRANSMISSION
#ifdef USE_DIFFUSE_TRANSMISSION_MAP
    surface.diffuse_transmission *= diffuseTransmissionMap.Sample(diffuseTransmissionMap_sampler, input.texCoord).a;
#endif
#ifdef USE_DIFFUSE_TRANSMISSION_COLOR_MAP
    surface.diffuse_transmission_color *=
        diffuseTransmissionColorMap.Sample(diffuseTransmissionColorMap_sampler, input.texCoord).rgb;
#endif
#endif
#ifdef USE_EMISSIVE_MAP
    surface.emissive *= emissiveMap.Sample(emissiveMap_sampler, input.texCoord).rgb;
#endif

    float3 color =
        shade_lit_surface(surface, input, front_facing, u_material.iblParams.x > 0.5, u_material.iblParams.y);
#ifdef ALPHA_TEST
    if (cutOut)
    {
        discard;
    }
#endif
#if defined(USE_SUBSURFACE) && !defined(ORDER_INDEPENDENT)
    return subsurface_output(color, alpha, input.position.xy, surface.subsurface_profile);
#else
    return ae_fragment_result(float4(color, alpha), input.position);
#endif
}
