// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#version 450

// Blinn-Phong lit surface: ambient + per-light diffuse and specular for
// the packed directional lights and the point and spot lights of the
// fragment's light cluster, the directional / spot
// casters' shadows, and distance fog. The per-frame, lights, shadow and
// fog code is shared with standard_material through the includes.
//
// NO_FOG (injected when the material's fog flag is off) compiles the
// fog blend out entirely; every other keyword is ignored here.

#include "include/bindings.glsl"
#include "include/per_frame.glsl"
#include "include/lights.glsl"
#include "include/light_clusters.glsl"
#include "include/shadows.glsl"
#include "include/fog.glsl"

layout(location = 0) in vec3 worldPosition;
layout(location = 1) in vec3 worldNormal;
layout(location = 2) in vec2 texCoord;
layout(location = 3) in vec3 cameraPosition;

layout(location = 0) out vec4 fragColor;

// std140: vec4 diffuseColor at 0, vec4 specular (rgb colour, a
// shininess) at 16, vec4 misc (x useTexture) at 32; 48 bytes.
layout(set = 2, binding = BINDING_MATERIAL_PARAMS, std140) uniform Material
{
    vec4 diffuseColor;
    vec4 specular; // rgb specular colour, a shininess
    vec4 misc;     // x useTexture
} u_material;

layout(set = 2, binding = BINDING_MATERIAL_ALBEDO_MAP) uniform texture2D diffuseMap_texture;
layout(set = 2, binding = BINDING_MATERIAL_ALBEDO_MAP + BINDING_SAMPLER_OFFSET) uniform sampler diffuseMap_sampler;
#define diffuseMap sampler2D(diffuseMap_texture, diffuseMap_sampler)

void main()
{
    vec3 N = normalize(worldNormal);
    vec3 V = normalize(cameraPosition - worldPosition);

    vec3 diffuseAlbedo = u_material.diffuseColor.rgb;
    if (u_material.misc.x != 0.0)
    {
        diffuseAlbedo *= texture(diffuseMap, texCoord).rgb;
    }
    vec3 specularColor = u_material.specular.rgb;
    float shininess = max(u_material.specular.a, 1.0);

    vec3 result = u_lights.ambient.rgb * diffuseAlbedo;

    for (int i = 0; i < u_lights.counts.x; ++i)
    {
        vec3 L = normalize(-u_lights.directional[i].direction.xyz);
        float nDotL = max(dot(N, L), 0.0);
        vec3 radiance = u_lights.directional[i].color.rgb;
        float shadow = directional_shadow(worldPosition, i, N, L);
        result += shadow * nDotL * radiance * diffuseAlbedo;
        if (nDotL > 0.0)
        {
            vec3 H = normalize(L + V);
            float nDotH = max(dot(N, H), 0.0);
            result += shadow * pow(nDotH, shininess) * radiance * specularColor;
        }
    }

    // The point and spot lights of this fragment's cluster, in packed
    // order: its point lights first, then its spot lights.
    uvec2 cluster = light_cluster(worldPosition);
    for (uint k = 0u; k < cluster.y; ++k)
    {
        int index = int(light_cluster_indices[cluster.x + k]);
        LocalLight light = local_lights[index];
        vec3 toLight = light.position.xyz - worldPosition;
        float dist = length(toLight);
        if (index < u_lights.counts.y)
        {
            float range = light.attenuation.x;
            if (range > 0.0 && dist > range)
            {
                continue;
            }
            vec3 L = toLight / max(dist, 0.0001);
            float constant = light.attenuation.y;
            float linear = light.attenuation.z;
            float quadratic = light.attenuation.w;
            float atten = 1.0 / (constant + linear * dist + quadratic * dist * dist);
            vec3 radiance = light.color.rgb * atten;
            float nDotL = max(dot(N, L), 0.0);
            result += nDotL * radiance * diffuseAlbedo;
            if (nDotL > 0.0)
            {
                vec3 H = normalize(L + V);
                float nDotH = max(dot(N, H), 0.0);
                result += pow(nDotH, shininess) * radiance * specularColor;
            }
        }
        else
        {
            int i = index - u_lights.counts.y;
            vec3 L = toLight / max(dist, 0.0001);
            float atten = spot_attenuation(light, L, dist);
            if (atten <= 0.0)
            {
                continue;
            }
            vec3 radiance = light.color.rgb * atten;
            float shadow = spot_shadow(worldPosition, i, N, L);
            float nDotL = max(dot(N, L), 0.0);
            result += shadow * nDotL * radiance * diffuseAlbedo;
            if (nDotL > 0.0)
            {
                vec3 H = normalize(L + V);
                float nDotH = max(dot(N, H), 0.0);
                result += shadow * pow(nDotH, shininess) * radiance * specularColor;
            }
        }
    }

#ifndef NO_FOG
    result = apply_fog(result, worldPosition, cameraPosition);
#endif
    fragColor = vec4(result, u_material.diffuseColor.a);
}
