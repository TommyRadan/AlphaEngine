// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// The lights of the view the scene pass renders, in set 0: the Lights
// block at BINDING_LIGHTS (the ambient sum, the counts and the
// directional lights) mirrors rendering_engine::gpu_lights and the
// LocalLights storage buffer at BINDING_LOCAL_LIGHTS (the point lights,
// then the spot lights) mirrors rendering_engine::gpu_local_light
// (lighting/packed_lights.hpp), byte-for-byte.
#ifndef AE_LIGHTS_GLSL
#define AE_LIGHTS_GLSL

#include "include/bindings.glsl"

const int MAX_DIRECTIONAL = 4;

struct DirectionalLight
{
    vec4 direction; // xyz normalized, w unused
    vec4 color;     // rgb radiance * intensity, a unused
};

// One point or spot light. A point light leaves direction and cone zero.
struct LocalLight
{
    vec4 position;    // xyz world, w unused
    vec4 direction;   // xyz normalized, from the light toward the scene (spot), w unused
    vec4 color;       // rgb radiance * intensity, a unused
    vec4 attenuation; // x range, y constant, z linear, w quadratic
    vec4 cone;        // x cos(outer angle), y cos(inner angle) (spot), zw unused
};

layout(set = 0, binding = BINDING_LIGHTS, std140) uniform Lights
{
    vec4 ambient;
    ivec4 counts; // x directional, y point, z spot
    DirectionalLight directional[MAX_DIRECTIONAL];
} u_lights;

layout(set = 0, binding = BINDING_LOCAL_LIGHTS, std430) readonly buffer LocalLights
{
    LocalLight local_lights[];
};

// Point light i, 0 <= i < u_lights.counts.y.
LocalLight point_light(int i)
{
    return local_lights[i];
}

// Spot light i, 0 <= i < u_lights.counts.z; the spots follow the points.
LocalLight spot_light(int i)
{
    return local_lights[u_lights.counts.y + i];
}

// Cone + range attenuation for a spot light, shared by every lit material
// so phong and standard agree on the falloff. @p L is the normalized
// fragment-to-light direction (as built by the point-light loop). Range
// attenuation matches the point lights; the cone term smoothsteps between
// the outer and inner half-angles, so the light is full strength inside
// the inner cone, fades to zero at the outer cone, and is zero beyond it.
float spot_attenuation(LocalLight light, vec3 L, float dist)
{
    vec4 attenuation = light.attenuation;
    float range = attenuation.x;
    if (range > 0.0 && dist > range)
    {
        return 0.0;
    }
    float rangeAtten = 1.0 / (attenuation.y + attenuation.z * dist + attenuation.w * dist * dist);

    vec3 spotDir = normalize(light.direction.xyz);
    float cosAngle = dot(-L, spotDir);
    float cosOuter = light.cone.x;
    float cosInner = light.cone.y;
    float coneAtten = smoothstep(cosOuter, cosInner, cosAngle);

    return rangeAtten * coneAtten;
}

#endif // AE_LIGHTS_GLSL
