// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// The lights a GPU ray tracer shades its hits with, as
// rendering_engine::traced_light packs them
// (rendering_engine/lighting/traced_lights.hpp), and the random numbers its
// samples draw: the lightmap bake (passes/lightmap_bake.hlsl) and the
// dynamic irradiance volumes (passes/dynamic_irradiance.hlsl) share them.
//
// traced_light_arriving gives what a light brings to a surface point before
// its shadow, and the ray that tests the shadow; the includer traces that
// ray through its own scene.
#ifndef AE_TRACED_LIGHTS_HLSLI
#define AE_TRACED_LIGHTS_HLSLI

// One light. A directional, point or spot light holds its colour, its
// position and range, its direction and the cosine of its outer angle, and
// its attenuation and the cosine of its inner angle. An area light holds
// its centre and range in positionRange; a rect's half extents or a disc's
// radius axes in directionOuter.xyz and attenuationInner.xyz, emitting
// along their cross product, and whether it emits from both faces in
// directionOuter.w; a tube's half axis in directionOuter.xyz and its radius
// in attenuationInner.x.
struct TracedLight
{
    float4 color;
    float4 positionRange;
    float4 directionOuter;
    float4 attenuationInner;
    uint type;
    uint pad0;
    uint pad1;
    uint pad2;
};

static const uint LIGHT_DIRECTIONAL = 1u;
static const uint LIGHT_POINT = 2u;
static const uint LIGHT_SPOT = 3u;
static const uint LIGHT_RECT = 4u;
static const uint LIGHT_DISC = 5u;
static const uint LIGHT_TUBE = 6u;
static const float PI = 3.14159265358979;

uint pcg(uint value)
{
    uint state = value * 747796405u + 2891336453u;
    uint word = ((state >> ((state >> 28u) + 4u)) ^ state) * 277803737u;
    return (word >> 22u) ^ word;
}

float next_random(inout uint state)
{
    state = pcg(state);
    return float(state >> 8) / 16777216.0;
}

// A light's range window (include/lights.hlsli's range_window).
float traced_range_window(float dist, float range)
{
    if (range <= 0.0)
    {
        return 1.0;
    }
    float ratio = dist / range;
    float window = saturate(1.0 - ratio * ratio * ratio * ratio);
    return window * window;
}

// A point on area light @p light, uniform by area, from the random numbers
// @p u, @p v and @p w (the rect, disc or tube as
// rendering_engine::sample_area_light picks it, its CPU twin): the point in
// @p position, the surface's outward normal in @p normal. Returns the
// light's surface area.
float area_light_sample(TracedLight light, float u, float v, float w, out float3 position, out float3 normal)
{
    float3 center = light.positionRange.xyz;
    float3 axisX = light.directionOuter.xyz;
    if (light.type != LIGHT_TUBE)
    {
        float3 axisY = light.attenuationInner.xyz;
        float3 across = cross(axisX, axisY);
        float twiceArea = length(across);
        normal = across / max(twiceArea, 1e-20);
        float a = 2.0 * u - 1.0;
        float b = 2.0 * v - 1.0;
        float area = 4.0 * twiceArea;
        if (light.type == LIGHT_DISC)
        {
            // Uniform by area: the radius goes as the square root.
            float r = sqrt(u);
            float phi = 2.0 * PI * v;
            a = r * cos(phi);
            b = r * sin(phi);
            area = PI * twiceArea;
        }
        position = center + axisX * a + axisY * b;
        return area;
    }

    float radius = light.attenuationInner.x;
    float halfLength = length(axisX);
    float3 axis = halfLength > 0.0 ? axisX / halfLength : float3(1.0, 0.0, 0.0);
    float3 helper = abs(axis.z) < 0.9 ? float3(0.0, 0.0, 1.0) : float3(1.0, 0.0, 0.0);
    float3 b1 = normalize(cross(axis, helper));
    float3 b2 = cross(axis, b1);
    float cylinder = 2.0 * PI * radius * 2.0 * halfLength;
    float caps = 4.0 * PI * radius * radius;
    float phi = 2.0 * PI * v;
    float3 around = b1 * cos(phi) + b2 * sin(phi);
    if (w * (cylinder + caps) < cylinder)
    {
        normal = around;
        position = center + axis * ((2.0 * u - 1.0) * halfLength) + around * radius;
    }
    else
    {
        // A cap: the rest of w picks the end, u the height over a
        // hemisphere uniformly by area (uniform in cos theta).
        float rest = saturate((w * (cylinder + caps) - cylinder) / caps);
        float end = rest < 0.5 ? 1.0 : -1.0;
        float sinTheta = sqrt(max(1.0 - u * u, 0.0));
        normal = axis * (end * u) + around * sinTheta;
        position = center + axis * (end * halfLength) + normal * radius;
    }
    return cylinder + caps;
}

// What @p light brings to the point @p p of normal @p n before its shadow:
// false when it brings nothing there, else true, with the light in
// @p arriving, the unit direction toward it in @p toLight and how far a
// shadow ray toward it reaches in @p far. An area light gives a one-sample
// estimate, from a point on its surface drawn from @p state: its radiance
// times its area, both cosines and the range window (of the distance to its
// centre, as the lit materials window it) over the squared distance.
bool traced_light_arriving(TracedLight light,
                           float3 p,
                           float3 n,
                           inout uint state,
                           out float3 arriving,
                           out float3 toLight,
                           out float far)
{
    arriving = float3(0.0, 0.0, 0.0);
    toLight = float3(0.0, 0.0, 1.0);
    far = 0.0;
    uint type = light.type;
    float strength = 1.0;
    if (type == LIGHT_DIRECTIONAL)
    {
        toLight = -light.directionOuter.xyz;
        far = 1e30;
    }
    else if (type >= LIGHT_RECT)
    {
        float u = next_random(state);
        float v = next_random(state);
        float w = next_random(state);
        float3 position;
        float3 normal;
        float area = area_light_sample(light, u, v, w, position, normal);
        float3 offset = position - p;
        float dist2 = dot(offset, offset);
        if (!(dist2 > 1e-12))
        {
            return false;
        }
        float dist = sqrt(dist2);
        toLight = offset / dist;
        float emitting = -dot(normal, toLight);
        if (type != LIGHT_TUBE && light.directionOuter.w > 0.5)
        {
            emitting = abs(emitting);
        }
        strength = max(emitting, 0.0) * area / dist2 *
                   traced_range_window(length(light.positionRange.xyz - p), light.positionRange.w);
        // Short of the surface, so geometry drawn at the light's surface
        // (its glowing mesh) does not shadow its own light.
        far = dist * 0.99;
    }
    else
    {
        float3 offset = light.positionRange.xyz - p;
        float dist = length(offset);
        if (dist <= 0.0)
        {
            return false;
        }
        toLight = offset / dist;
        far = dist;
        float3 a = light.attenuationInner.xyz;
        strength = traced_range_window(dist, light.positionRange.w) / max(a.x + a.y * dist + a.z * dist * dist, 1e-6);
        if (type == LIGHT_SPOT)
        {
            strength *=
                smoothstep(light.directionOuter.w, light.attenuationInner.w, dot(-toLight, light.directionOuter.xyz));
        }
    }
    // Negated so a NaN (a degenerate light) is skipped, never summed.
    float facing = dot(n, toLight);
    if (!(facing > 0.0) || !(strength > 0.0))
    {
        return false;
    }
    arriving = light.color.xyz * (strength * facing);
    return true;
}

#endif // AE_TRACED_LIGHTS_HLSLI
