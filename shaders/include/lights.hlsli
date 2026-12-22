// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// The lights of the view the scene pass renders, in set 0: the Lights
// constant buffer at BINDING_LIGHTS (the ambient sum, the counts and the
// directional lights) mirrors rendering_engine::gpu_lights and the
// LocalLights structured buffer at BINDING_LOCAL_LIGHTS (the point lights,
// then the spot lights) mirrors rendering_engine::gpu_local_light
// (lighting/packed_lights.hpp), byte-for-byte. The IES profiles the point
// and spot lights are shaped by are the layers of the texture array at
// BINDING_LIGHT_PROFILES (lighting/light_profiles.hpp).
#ifndef AE_LIGHTS_HLSLI
#define AE_LIGHTS_HLSLI

#include "include/bindings.hlsli"
#include "include/light_function_space.hlsli"

static const int MAX_DIRECTIONAL = 4;

// A directional light. One with a light function holds its layer of the
// light-function atlas in function w (-1 for none), the tangent its
// plane's tiles run along in function xyz and a tile's size in metres in
// direction w.
struct DirectionalLight
{
    float4 direction; // xyz normalized, w the light function's tile size
    float4 color;     // rgb radiance * intensity, a unused
    float4 function;  // xyz the light function's tangent, w its layer (-1 for none)
};

// One point, spot or area light. A point light leaves direction and cone
// zero. An area light holds its centre in position, its range in
// attenuation x and its shape in cone w (0 rect, 1 disc, 2 tube): a rect
// its half-width axis in direction xyz (w 1 when it emits from both faces)
// and its half-height axis in cone xyz, emitting along
// cross(direction.xyz, cone.xyz); a disc its two radius axes there, the
// same way; a tube its half axis in direction xyz and its radius in
// cone x. A point or spot light shaped by an IES profile holds its layer
// in profile w (-1 for none), its nadir in direction xyz and its
// horizontal angle 0 in profile xyz; one with a light function its layer
// of the light-function atlas in cone z (-1 for none) and the same frame.
struct LocalLight
{
    float4 position;    // xyz world, w the first shadow tile (-1 for none)
    float4 direction;   // xyz normalized, from the light toward the scene (spot); first axis (area)
    float4 color;       // rgb radiance * intensity, a unused
    float4 attenuation; // x range, y constant, z linear, w quadratic
    float4 cone;        // x cos(outer angle), y cos(inner angle) (spot), z light function layer; xyz second axis, w shape (area)
    float4 profile;     // xyz the IES profile's horizontal angle 0, w its layer (-1 for none)
};

struct Lights
{
    float4 ambient;
    int4 counts; // x directional, y point, z spot, w area
    DirectionalLight directional[MAX_DIRECTIONAL];
};

[[vk::binding(BINDING_LIGHTS, 0)]] ConstantBuffer<Lights> u_lights;

[[vk::binding(BINDING_LOCAL_LIGHTS, 0)]] StructuredBuffer<LocalLight> local_lights;

// The IES profiles' tables (assets/ies_profile.hpp), a layer each: column i
// the horizontal angle 360 i / width degrees, row j the vertical angle
// 180 j / (height - 1) degrees from the nadir, each value the candela over
// the profile's peak.
[[vk::binding(BINDING_LIGHT_PROFILES, 0)]] Texture2DArray<float> light_profiles;

// A table's size, assets::ies_table_width and ies_table_height.
static const int LIGHT_PROFILE_WIDTH = 64;
static const int LIGHT_PROFILE_HEIGHT = 128;
static const float LIGHT_PROFILE_PI = 3.14159265359;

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

// Area light i, 0 <= i < u_lights.counts.w; the area lights follow the
// spots.
LocalLight area_light(int i)
{
    return local_lights[u_lights.counts.y + u_lights.counts.z + i];
}

// The window that takes a light of range `range` smoothly to zero at that
// distance: (1 - (d / r)^4)^2, clamped to [0, 1] (Karis, "Real Shading in
// Unreal Engine 4", 2013). It stays close to 1 over most of the range, so
// the falloff it multiplies keeps its shape, and reaches zero with a zero
// slope at the range, so the light ends without a ring. A light without a
// range (0) is never windowed.
float range_window(float dist, float range)
{
    if (range <= 0.0)
    {
        return 1.0;
    }
    float ratio = dist / range;
    float ratio2 = ratio * ratio;
    float window = clamp(1.0 - ratio2 * ratio2, 0.0, 1.0);
    return window * window;
}

// The light functions' layers (lighting/light_functions.hpp), drawn this
// frame, each over the light's space (include/light_function_space.hlsli),
// read texel by texel through no sampler.
[[vk::binding(BINDING_LIGHT_FUNCTIONS, 0)]] Texture2DArray<float4> light_functions;

// A layer's size, rendering_engine::light_function_size.
static const int LIGHT_FUNCTION_SIZE = 256;

// The colour of layer `layer` at uv, filtered bilinearly between its four
// nearest texels, repeating past its edges when `repeat` is set and clamped
// to them otherwise.
float3 light_function_fetch(int layer, float2 uv, bool repeat)
{
    float2 texel = uv * float(LIGHT_FUNCTION_SIZE) - 0.5;
    float2 first = floor(texel);
    float2 f = texel - first;
    int2 a = int2(first);
    int2 b = a + 1;
    if (repeat)
    {
        a = ((a % LIGHT_FUNCTION_SIZE) + LIGHT_FUNCTION_SIZE) % LIGHT_FUNCTION_SIZE;
        b = ((b % LIGHT_FUNCTION_SIZE) + LIGHT_FUNCTION_SIZE) % LIGHT_FUNCTION_SIZE;
    }
    else
    {
        a = clamp(a, 0, LIGHT_FUNCTION_SIZE - 1);
        b = clamp(b, 0, LIGHT_FUNCTION_SIZE - 1);
    }
    float3 c00 = light_functions.Load(int4(a.x, a.y, layer, 0)).rgb;
    float3 c10 = light_functions.Load(int4(b.x, a.y, layer, 0)).rgb;
    float3 c01 = light_functions.Load(int4(a.x, b.y, layer, 0)).rgb;
    float3 c11 = light_functions.Load(int4(b.x, b.y, layer, 0)).rgb;
    return lerp(lerp(c00, c10, f.x), lerp(c01, c11, f.x), f.y);
}

// What a point or spot light's function multiplies its colour by toward a
// point whose normalized fragment-to-light direction is L: 1 for a light
// without one, and for every light on the reduced lit path (AE_REDUCED_LIT,
// include/lit_shading.hlsli).
float3 local_light_function(LocalLight light, float3 L, bool spot)
{
#ifdef AE_REDUCED_LIT
    return ((float3)(1.0));
#else
    if (light.cone.z < 0.0)
    {
        return ((float3)(1.0));
    }
    float3 forward = normalize(light.direction.xyz);
    float3 tangent = light.profile.xyz;
    float3 leaving = -L;
    float3 d = float3(dot(leaving, forward), dot(leaving, tangent), dot(leaving, cross(forward, tangent)));
    float cosOuter = clamp(light.cone.x, 1e-4, 1.0);
    float tanOuter = sqrt(max(1.0 - cosOuter * cosOuter, 0.0)) / cosOuter;
    int kind = spot ? LIGHT_FUNCTION_SPOT : LIGHT_FUNCTION_POINT;
    return light_function_fetch(int(light.cone.z), light_function_uv(kind, d, tanOuter), false);
#endif
}

// A point or spot light's colour toward a point whose normalized
// fragment-to-light direction is L, shaped by its light function.
float3 local_light_color(LocalLight light, float3 L, bool spot)
{
    return light.color.rgb * local_light_function(light, L, spot);
}

// Directional light i's colour at worldPosition, shaped by its light
// function: the tile of its plane the point falls in. The reduced lit path
// takes the colour as it is.
float3 directional_light_color(int i, float3 worldPosition)
{
    DirectionalLight light = u_lights.directional[i];
#ifdef AE_REDUCED_LIT
    return light.color.rgb;
#else
    if (light.function.w < 0.0)
    {
        return light.color.rgb;
    }
    float3 forward = normalize(light.direction.xyz);
    float3 tangent = light.function.xyz;
    float2 plane = float2(dot(worldPosition, tangent), dot(worldPosition, cross(forward, tangent))) /
                   max(light.direction.w, 1e-3);
    return light.color.rgb * light_function_fetch(int(light.function.w), frac(plane), true);
#endif
}

// How much of a light's radiance its IES profile lets leave toward a point
// whose normalized fragment-to-light direction is L: its table filtered
// bilinearly between its four nearest entries, wrapping around the axis
// and clamped at the nadir and the zenith (assets::sample_ies_table is the
// CPU twin), and 1 for a light without a profile and on the reduced lit
// path.
float light_profile(LocalLight light, float3 L)
{
#ifdef AE_REDUCED_LIT
    return 1.0;
#else
    if (light.profile.w < 0.0)
    {
        return 1.0;
    }
    float3 axis = normalize(light.direction.xyz);
    float3 across = light.profile.xyz;
    float3 bitangent = cross(axis, across);
    float3 leaving = -L;
    float vertical = acos(clamp(dot(leaving, axis), -1.0, 1.0));
    float horizontal = atan2(dot(leaving, bitangent), dot(leaving, across));
    float x = horizontal / (2.0 * LIGHT_PROFILE_PI) * float(LIGHT_PROFILE_WIDTH);
    float y = vertical / LIGHT_PROFILE_PI * float(LIGHT_PROFILE_HEIGHT - 1);
    float xFloor = floor(x);
    float yFloor = floor(y);
    float2 f = float2(x - xFloor, y - yFloor);
    int x0 = ((int(xFloor) % LIGHT_PROFILE_WIDTH) + LIGHT_PROFILE_WIDTH) % LIGHT_PROFILE_WIDTH;
    int x1 = (x0 + 1) % LIGHT_PROFILE_WIDTH;
    int y0 = clamp(int(yFloor), 0, LIGHT_PROFILE_HEIGHT - 1);
    int y1 = min(y0 + 1, LIGHT_PROFILE_HEIGHT - 1);
    int layer = int(light.profile.w);
    float a = light_profiles.Load(int4(x0, y0, layer, 0));
    float b = light_profiles.Load(int4(x1, y0, layer, 0));
    float c = light_profiles.Load(int4(x0, y1, layer, 0));
    float d = light_profiles.Load(int4(x1, y1, layer, 0));
    return lerp(lerp(a, b, f.x), lerp(c, d, f.x), f.y);
#endif
}

// How much of a point or spot light's radiance reaches distance `dist`:
// the inverse of its constant / linear / quadratic attenuation polynomial,
// times the range window above. With the default coefficients (constant 1,
// linear 0, quadratic 1) the polynomial is the inverse-square law d^2 with
// the constant keeping it finite at the light; zero at and past the range,
// which is where the light clusters stop listing the light.
float local_light_falloff(LocalLight light, float dist)
{
    float4 attenuation = light.attenuation;
    float window = range_window(dist, attenuation.x);
    return window / (attenuation.y + attenuation.z * dist + attenuation.w * dist * dist);
}

// Cone + distance attenuation for a spot light, shared by every lit
// material so phong and standard agree on the falloff. @p L is the
// normalized fragment-to-light direction (as built by the point-light
// loop). The distance falloff matches the point lights
// (local_light_falloff); the cone term smoothsteps between the outer and
// inner half-angles, so the light is full strength inside the inner cone,
// fades to zero at the outer cone, and is zero beyond it.
float spot_attenuation(LocalLight light, float3 L, float dist)
{
    float rangeAtten = local_light_falloff(light, dist);
    if (rangeAtten <= 0.0)
    {
        return 0.0;
    }

    float3 spotDir = normalize(light.direction.xyz);
    float cosAngle = dot(-L, spotDir);
    float cosOuter = light.cone.x;
    float cosInner = light.cone.y;
    float coneAtten = smoothstep(cosOuter, cosInner, cosAngle);

    return rangeAtten * coneAtten * light_profile(light, L);
}

// Distance attenuation for a point light toward a fragment whose
// normalized fragment-to-light direction is @p L: its falloff
// (local_light_falloff) shaped by its IES profile.
float point_attenuation(LocalLight light, float3 L, float dist)
{
    float atten = local_light_falloff(light, dist);
    if (atten <= 0.0)
    {
        return 0.0;
    }
    return atten * light_profile(light, L);
}

#endif // AE_LIGHTS_HLSLI
