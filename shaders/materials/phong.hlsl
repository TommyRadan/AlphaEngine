// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// Blinn-Phong lit surface. The vertex stage hands the fragment stage the
// world-space position and normal, plus the camera position the per-frame
// block carries; the fragment stage adds ambient + per-light diffuse and
// specular for the packed directional lights and the point and spot lights
// of the fragment's light cluster, the directional / spot casters'
// shadows, and the atmosphere's air and the fog in front of the surface. The
// per-frame, lights, shadow and fog code is shared with standard_material
// through the includes.
//
// NO_FOG (injected when the material's fog flag is off) compiles the air
// and the fog out entirely; every other keyword is ignored here.

#include "include/bindings.hlsli"
#include "include/per_frame.hlsli"
#include "include/per_draw.hlsli"
#include "include/lights.hlsli"
#include "include/light_clusters.hlsli"
#include "include/shadows.hlsli"
#include "include/ray_traced_shadows.hlsli"
#include "include/aerial_perspective.hlsli"
#include "include/ambient_occlusion.hlsli"
#include "include/baked_lighting.hlsli"
#include "include/area_lights.hlsli"

struct vertex_input
{
    [[vk::location(0)]] float3 position : POSITION;
    [[vk::location(1)]] float2 uv : TEXCOORD0;
    [[vk::location(2)]] float3 normal : NORMAL;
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
    BAKED_LIGHTING_VARYING
};

// A constant buffer: float4 diffuseColor at 0, float4 specular (rgb
// colour, a shininess) at 16, float4 misc (x useTexture) at 32; 48 bytes.
struct Material
{
    float4 diffuseColor;
    float4 specular; // rgb specular colour, a shininess
    float4 misc;     // x useTexture
};

[[vk::binding(BINDING_MATERIAL_PARAMS, 2)]] ConstantBuffer<Material> u_material;
[[vk::binding(BINDING_MATERIAL_ALBEDO_MAP, 2)]] Texture2D diffuseMap;
[[vk::binding(BINDING_MATERIAL_ALBEDO_MAP + BINDING_SAMPLER_OFFSET, 2)]] SamplerState diffuseMap_sampler;

vertex_output vs_main(vertex_input input)
{
    DrawData draw = draw_record(input.instance);
    vertex_output output;
    float4 world = mul(draw.modelMatrix, float4(input.position, 1.0));
    output.worldPosition = world.xyz;
    // The per-draw normal matrix is the inverse-transpose of the
    // model's 3x3, so non-uniform scale does not skew the normal.
    output.worldNormal = mul((float3x3)draw.normalMatrix, input.normal);
    output.texCoord = input.uv;
    output.cameraPosition = u_frame.cameraPosition.xyz;
    output.position = mul(u_frame.viewProjectionMatrix, world);
    baked_lighting_vertex(draw, input, output);
    return output;
}

float4 ps_main(vertex_output input) : SV_Target0
{
    float3 N = normalize(input.worldNormal);
    float3 V = normalize(input.cameraPosition - input.worldPosition);

    float3 diffuseAlbedo = u_material.diffuseColor.rgb;
    if (u_material.misc.x != 0.0)
    {
        diffuseAlbedo *= diffuseMap.Sample(diffuseMap_sampler, input.texCoord).rgb;
    }
    float3 specularColor = u_material.specular.rgb;
    float shininess = max(u_material.specular.a, 1.0);

    // The draw's lightmap, where it has one, stands in for the flat
    // ambient; the screen-space occlusion darkens the ambient term alone.
    float3 ambient =
        scene_diffuse_irradiance(input.worldPosition, N, BAKED_LIGHTING_COORD(input), u_lights.ambient.rgb);
    float3 result = ambient * diffuseAlbedo * scene_ambient_occlusion(input.position, input.worldPosition);

    for (int i = 0; i < u_lights.counts.x; ++i)
    {
        float3 L = normalize(-u_lights.directional[i].direction.xyz);
        float nDotL = max(dot(N, L), 0.0);
        float3 radiance =
            directional_light_color(i, input.worldPosition) * directional_shadow_transmittance(input.worldPosition, i);
        float shadow = sun_shadow(input.position, input.worldPosition, i, N, L);
        result += shadow * nDotL * radiance * diffuseAlbedo;
        if (nDotL > 0.0)
        {
            float3 H = normalize(L + V);
            float nDotH = max(dot(N, H), 0.0);
            result += shadow * pow(nDotH, shininess) * radiance * specularColor;
        }
    }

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
            float3 L = toLight / max(dist, 0.0001);
            float atten = point_attenuation(light, L, dist);
            if (atten <= 0.0)
            {
                continue;
            }
            float3 radiance = local_light_color(light, L, false) * atten;
            float nDotL = max(dot(N, L), 0.0);
            result += nDotL * radiance * diffuseAlbedo;
            if (nDotL > 0.0)
            {
                float3 H = normalize(L + V);
                float nDotH = max(dot(N, H), 0.0);
                result += pow(nDotH, shininess) * radiance * specularColor;
            }
        }
        else if (index >= u_lights.counts.y + u_lights.counts.z)
        {
            // An area light, approximately: its diffuse integral (its form
            // factor times pi, the irradiance it gives per unit of its
            // radiance, as a point light's N.L is), and a specular highlight
            // from its representative point (area_lights.hlsli), scaled by
            // the same irradiance. The highlight keeps the light's position,
            // not its shape or the blur of a broad lobe.
            float window = range_window(dist, light.attenuation.x);
            if (window <= 0.0)
            {
                continue;
            }
            AreaLightIntegrals area = area_light_integrals(input.worldPosition,
                                                           N,
                                                           V,
                                                           light.position.xyz,
                                                           light.direction,
                                                           light.cone,
                                                           float4(1.0, 0.0, 0.0, 1.0),
                                                           float2(0.0, 0.0));
            float shadow = area_shadow(
                input.worldPosition, index - u_lights.counts.y - u_lights.counts.z, N, toLight / max(dist, 0.0001));
            float irradiance = area.diffuse * PI * shadow;
            float3 radiance = light.color.rgb * window;
            result += irradiance * radiance * diffuseAlbedo;
            if (irradiance > 0.0)
            {
                float3 nearest = area_light_representative_point(
                    input.worldPosition, reflect(-V, N), light.position.xyz, light.direction, light.cone);
                float3 L = normalize(nearest - input.worldPosition);
                float3 H = normalize(L + V);
                float nDotH = max(dot(N, H), 0.0);
                result += irradiance * pow(nDotH, shininess) * radiance * specularColor;
            }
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
            float nDotL = max(dot(N, L), 0.0);
            result += shadow * nDotL * radiance * diffuseAlbedo;
            if (nDotL > 0.0)
            {
                float3 H = normalize(L + V);
                float nDotH = max(dot(N, H), 0.0);
                result += shadow * pow(nDotH, shininess) * radiance * specularColor;
            }
        }
    }

#ifndef NO_FOG
    result = apply_air_and_fog(result, input.worldPosition, input.cameraPosition);
#endif
    return float4(result, u_material.diffuseColor.a);
}
