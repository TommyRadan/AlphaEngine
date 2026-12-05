// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// PBR metal/roughness surface: the decals of the fragment's light cluster
// blended into its albedo, normal, roughness and metalness
// (include/decals.hlsli), then Cook-Torrance direct lighting for the
// packed directional lights and the point and spot lights of the
// fragment's light cluster (with the directional shadow and the point and
// spot lights' atlas shadows), image-based ambient from the environment
// tables when one is attached, emissive, and distance fog. The
// per-frame, lights, shadow, fog and BRDF code is shared with
// phong_material through the includes.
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
//   HAS_TANGENTS       the vertex stage forwards a tangent frame
//   SKINNED            the joint indices (location 4) and weights (5) of
//                      the skinned record move the vertex by the draw's
//                      joint palette (include/per_draw.hlsli) before the
//                      model matrix
//   INSTANCED          each instance's model matrix (locations 6-9) and
//                      tint (10) come from the per-instance stream and
//                      place the vertex instead of the draw's
//   WIREFRAME          unlit base colour, for the line-rasterized view
//   NO_FOG             skip the fog blend (the material's fog flag is
//                      off); the default variant is fogged
//   ALPHA_TEST         discard where the surface alpha falls below the
//                      cutoff (iblParams.z) and write the rest opaque
// A variant without a keyword carries no sampling code for that map.

#include "include/bindings.hlsli"
#include "include/per_frame.hlsli"
#include "include/per_draw.hlsli"
#include "include/lights.hlsli"
#include "include/light_clusters.hlsli"
#include "include/decals.hlsli"
#include "include/shadows.hlsli"
#include "include/fog.hlsli"
#include "include/brdf.hlsli"
#include "include/ambient_occlusion.hlsli"
#include "include/baked_lighting.hlsli"
#include "include/local_reflections.hlsli"
#include "include/screen_space_reflections.hlsli"
#ifdef AE_MATERIAL_BY_INDEX
#include "include/bindless.hlsli"
#endif

#if defined(HAS_TANGENTS) && defined(USE_NORMAL_MAP)
#define NORMAL_MAPPED
#endif

struct vertex_input
{
    [[vk::location(0)]] float3 position : POSITION;
    [[vk::location(1)]] float2 uv : TEXCOORD0;
    [[vk::location(2)]] float3 normal : NORMAL;
#ifdef HAS_TANGENTS
    [[vk::location(3)]] float4 tangent : TANGENT;
#endif
#ifdef SKINNED
    [[vk::location(4)]] uint4 joints : BLENDINDICES;
    [[vk::location(5)]] float4 weights : BLENDWEIGHT;
#endif
#ifdef INSTANCED
    // The per-instance record (mesh_instance): the instance's model matrix,
    // a column per attribute, and its tint.
    [[vk::location(6)]] float4 instanceModel0 : INSTANCE_MODEL0;
    [[vk::location(7)]] float4 instanceModel1 : INSTANCE_MODEL1;
    [[vk::location(8)]] float4 instanceModel2 : INSTANCE_MODEL2;
    [[vk::location(9)]] float4 instanceModel3 : INSTANCE_MODEL3;
    [[vk::location(10)]] float4 instanceTint : INSTANCE_TINT;
#endif
    uint instance : SV_InstanceID;
    BAKED_LIGHTING_VERTEX_INPUT
};

struct vertex_output
{
    // The depth pre-pass runs this same stage in a depth-only pipeline and
    // the scene pass then compares against the depth it wrote, so the clip
    // position must come out bit-identical in both pipelines.
    precise float4 position : SV_Position;
    [[vk::location(0)]] float3 worldPosition : WORLD_POSITION;
    [[vk::location(1)]] float3 worldNormal : WORLD_NORMAL;
    [[vk::location(2)]] float2 texCoord : TEXCOORD0;
    [[vk::location(3)]] float3 cameraPosition : CAMERA_POSITION;
#ifdef HAS_TANGENTS
    [[vk::location(4)]] float4 worldTangent : WORLD_TANGENT;
#endif
#ifdef INSTANCED
    // The instance's tint, which multiplies the base colour.
    [[vk::location(5)]] nointerpolation float4 tint : INSTANCE_TINT;
#endif
#ifdef AE_MATERIAL_BY_INDEX
    // The draw's material slot, which the fragment stage has no instance
    // index to find itself.
    [[vk::location(BINDING_MATERIAL_SLOT_LOCATION)]] nointerpolation uint ae_material_slot : AE_MATERIAL_SLOT;
#endif
    BAKED_LIGHTING_VARYING
};

#ifdef INSTANCED
// The inverse-transpose of m: its columns are the cross products of the
// pairs of m's columns over its determinant.
float3x3 inverse_transpose(float3x3 m)
{
    float3x3 columns = transpose(m);
    float3 c0 = columns[0];
    float3 c1 = columns[1];
    float3 c2 = columns[2];
    float3 r0 = cross(c1, c2);
    float determinant = dot(c0, r0);
    return transpose(float3x3(r0, cross(c2, c0), cross(c0, c1))) / determinant;
}
#endif

vertex_output vs_main(vertex_input input)
{
#ifdef INSTANCED
    // An instanced draw is a direct draw whose instance index counts its
    // instances, so it reads its record at the pushed index alone.
    DrawData draw = draw_record_pushed();
#else
    DrawData draw = draw_record(input.instance);
#endif
    vertex_output output;
#ifdef SKINNED
    // The palette maps the bind pose into the mesh node's space, so the
    // skinned vertex then rides the model matrix like any other. Joints
    // are rigid (rotation, translation, uniform scale), so the skin's 3x3
    // carries the normal and tangent directions; the fragment stage
    // renormalises them.
    float4x4 skin = skin_matrix(draw, input.joints, input.weights);
    float4 localPosition = mul(skin, float4(input.position, 1.0));
    float3 localNormal = mul((float3x3)skin, input.normal);
#else
    float4 localPosition = float4(input.position, 1.0);
    float3 localNormal = input.normal;
#endif

#ifdef INSTANCED
    // The instance's own placement stands in for the draw's: its normal
    // matrix, the inverse-transpose of its 3x3, is worked out per vertex,
    // as no per-instance record holds one.
    float4x4 modelMatrix =
        transpose(float4x4(input.instanceModel0, input.instanceModel1, input.instanceModel2, input.instanceModel3));
    float3x3 normalMatrix = inverse_transpose((float3x3)modelMatrix);
    output.tint = input.instanceTint;
#else
    float4x4 modelMatrix = draw.modelMatrix;
    // The per-draw normal matrix is the inverse-transpose of the
    // model's 3x3, so non-uniform scale does not skew the normal.
    float3x3 normalMatrix = (float3x3)draw.normalMatrix;
#endif
    float4 world = mul(modelMatrix, localPosition);
    output.worldPosition = world.xyz;
    output.worldNormal = mul(normalMatrix, localNormal);
#ifdef HAS_TANGENTS
    // The tangent is a direction along the surface, so it rides
    // the model matrix directly; the handedness sign passes
    // through in .w to rebuild the bitangent.
#ifdef SKINNED
    float3 localTangent = mul((float3x3)skin, input.tangent.xyz);
#else
    float3 localTangent = input.tangent.xyz;
#endif
    output.worldTangent = float4(mul((float3x3)modelMatrix, localTangent), input.tangent.w);
#endif
    output.texCoord = input.uv;
    output.cameraPosition = u_frame.cameraPosition.xyz;
    output.position = mul(u_frame.viewProjectionMatrix, world);
#ifdef AE_MATERIAL_BY_INDEX
    output.ae_material_slot = draw_material_slot(draw);
#endif
    baked_lighting_vertex(draw, input, output);
    return output;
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
    // A texture (even) and a sampler (odd) index per map, in the order
    // albedo, normal, metalness / ORM, roughness, emissive, occlusion,
    // irradiance, prefiltered, BRDF table.
    uint4 maps[5];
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
#else
// A constant buffer, four float4 rows, 64 bytes
// (standard_material::material_ubo_size).
struct Material
{
    float4 baseColor;
    float4 emissive;  // rgb colour, a intensity
    float4 params;    // x metalness, y roughness, z opacity, w occlusion strength
    float4 iblParams; // x enabled, y intensity, z alpha cutoff (ALPHA_TEST)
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
#endif

float3 shading_normal(vertex_output input, bool front_facing)
{
    float3 N = normalize(input.worldNormal);
#ifdef NORMAL_MAPPED
    // Gram-Schmidt re-orthonormalize the interpolated tangent
    // against the normal, then rebuild the bitangent with the
    // stored handedness.
    float3 T = normalize(input.worldTangent.xyz - N * dot(N, input.worldTangent.xyz));
    float3 B = cross(N, T) * input.worldTangent.w;
    float3 sampled = normalMap.Sample(normalMap_sampler, input.texCoord).xyz * 2.0 - 1.0;
    N = normalize(mul(sampled, float3x3(T, B, N)));
#endif
    // Only a double-sided material (no culling) draws back faces: they
    // shade as the other side of the surface, with the normal reversed.
    return front_facing ? N : -N;
}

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

// Image-based ambient: diffuse irradiance plus prefiltered specular
// weighted by the split-sum environment BRDF. The prefiltered cube
// is the skybox mip chain, so perceptual roughness selects the LOD.
float3 ibl_ambient(float3 worldPosition,
                   float3 N,
                   float3 V,
                   float3 albedo,
                   float metalness,
                   float roughness,
                   float3 F0,
                   float4 bakedCoord)
{
    float nDotV = max(dot(N, V), 0.0);
    float3 F = fresnel_schlick_roughness(nDotV, F0, roughness);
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
    float2 envBrdf = brdfLut.Sample(brdfLut_sampler, float2(nDotV, roughness)).rg;
    float3 specular = prefiltered * (F * envBrdf.x + envBrdf.y);

    return (kD * diffuse + specular) * u_material.iblParams.y;
}

float4 ps_main(vertex_output input, bool front_facing : SV_IsFrontFace) : SV_Target0
{
#ifdef AE_MATERIAL_BY_INDEX
    material_slot = input.ae_material_slot;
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
    return float4(albedo, alpha);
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

    float3 N = shading_normal(input, front_facing);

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
    float3 F0 = lerp(((float3)(0.04)), albedo, metalness);

    float3 Lo = ((float3)(0.0));

    for (int i = 0; i < u_lights.counts.x; ++i)
    {
        float3 L = normalize(-u_lights.directional[i].direction.xyz);
        float3 radiance = u_lights.directional[i].color.rgb;
        float shadow = directional_shadow(input.worldPosition, i, N, L);
        Lo += shadow * brdf(N, V, L, radiance, albedo, metalness, roughness, F0);
    }

    // The point and spot lights of this fragment's cluster, in packed
    // order: its point lights first, then its spot lights.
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
            Lo += shadow * brdf(N, V, L, radiance, albedo, metalness, roughness, F0);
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
            Lo += shadow * brdf(N, V, L, radiance, albedo, metalness, roughness, F0);
        }
    }

    float3 ambient;
    if (u_material.iblParams.x > 0.5)
    {
        ambient =
            ibl_ambient(input.worldPosition, N, V, albedo, metalness, roughness, F0, BAKED_LIGHTING_COORD(input));
    }
    else
    {
        // Flat ambient fallback when no environment is attached;
        // pure metals reflect nothing without one, so the ambient
        // diffuse fades out as metalness rises.
        ambient = scene_diffuse_irradiance(input.worldPosition, N, BAKED_LIGHTING_COORD(input), u_lights.ambient.rgb) *
                  albedo * (1.0 - metalness);
    }
    // The material's own occlusion and the screen's both stand for what
    // hides the environment from the surface, so the stronger one applies
    // rather than their product. Direct light is never occluded here.
    ambient *= min(occlusion, scene_ambient_occlusion(input.position, input.worldPosition));

    float3 emissive = u_material.emissive.rgb * u_material.emissive.a;
#ifdef USE_EMISSIVE_MAP
    emissive *= emissiveMap.Sample(emissiveMap_sampler, input.texCoord).rgb;
#endif

    float3 color = ambient + Lo + emissive;
#ifndef NO_FOG
    color = apply_fog(color, input.worldPosition, input.cameraPosition);
#endif
#ifdef ALPHA_TEST
    if (cutOut)
    {
        discard;
    }
#endif
    return float4(color, alpha);
}
