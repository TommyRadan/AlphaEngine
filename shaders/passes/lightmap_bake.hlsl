// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// The lightmap bake's path tracer (rendering_engine/lighting/lightmap_baker.hpp).
//
// Without BAKE_RESOLVE, one invocation per lightmap texel traces a run of
// paths from the texel's surface point, each leaving along a cosine-weighted
// direction about its normal, through the scene's static triangles by their
// bounding volume hierarchy (assets/bvh.hpp, which intersect_bvh walks the
// same way on the CPU), and adds what they carry back to the texel's sum.
// A dispatch covers the run of texels from texelOffset, so a long bake is
// cut into short submissions; a texel's random numbers follow its index in
// the whole bake, so the cut changes nothing.
//
// A path picks up, at every surface it meets, that surface's emission and
// the direct light of the scene's lights there, each tested with a shadow
// ray, both times what the path has kept of the surfaces before; it ends in
// the sky, whose radiance is the environment's cube in the path's direction
// where the scene has an environment (sky.w is 1), else the scene's ambient
// light, or after its last bounce. The average of a texel's paths is the
// light arriving at it over its hemisphere, cosine-weighted: the irradiance
// over pi a lightmap holds.
// It is indirect light only, since the lit materials add the lights' direct
// light at run time. Each path's random numbers come from the bake's seed,
// the texel and the sample's index, so a bake is the same on every run.
//
// With BAKE_DISTANCE, one invocation per texel instead casts a run of rays
// from the texel's point about its normal, spread by a power of the cosine
// (ray.z), and adds each one's distance to the nearest surface, no further
// than ray.y, and that distance squared: an irradiance probe's visibility
// moments (assets/irradiance_volume.hpp), whose average is the mean distance
// and mean squared distance the volume's Chebyshev test reads.
//
// With BAKE_RESOLVE, one invocation per texel writes its average, the sum
// over its sample count, into the output texture at the texel's place in a
// row of the bake's width.

#include "include/bindings.hlsli"

struct Params
{
    uint texelCount;
    uint sampleBase;
    uint samplesPerPass;
    uint bounces;
    uint seed;
    uint lightCount;
    uint width;
    uint nodeCount;
    uint texelOffset;
    uint pad0;
    uint pad1;
    uint pad2;
    float4 sky;
    float4 ray;
};

struct Triangle
{
    float4 a;
    float4 b;
    float4 c;
    float4 normal;
    float4 albedo;
    float4 emissive;
};

struct Node
{
    float3 boundsMin;
    uint first;
    float3 boundsMax;
    uint count;
};

struct Texel
{
    float4 position;
    float4 normal;
};

// One light. A directional, point or spot light holds its colour, its
// position and range, its direction and the cosine of its outer angle, and
// its attenuation and the cosine of its inner angle. An area light holds
// its centre and range in positionRange; a rect's half extents or a disc's
// radius axes in directionOuter.xyz and attenuationInner.xyz, emitting
// along their cross product, and whether it emits from both faces in
// directionOuter.w; a tube's half axis in directionOuter.xyz and its radius
// in attenuationInner.x.
struct BakeLight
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
static const uint STACK_SIZE = 64u;

[[vk::binding(BINDING_LIGHTMAP_BAKE_PARAMS, 0)]] ConstantBuffer<Params> u_params;
[[vk::binding(BINDING_LIGHTMAP_BAKE_ACCUMULATION, 0)]] RWStructuredBuffer<float4> u_accumulation;

#ifndef BAKE_RESOLVE
[[vk::binding(BINDING_LIGHTMAP_BAKE_TRIANGLES, 0)]] StructuredBuffer<Triangle> u_triangles;
[[vk::binding(BINDING_LIGHTMAP_BAKE_NODES, 0)]] StructuredBuffer<Node> u_nodes;
[[vk::binding(BINDING_LIGHTMAP_BAKE_TEXELS, 0)]] StructuredBuffer<Texel> u_texels;
[[vk::binding(BINDING_LIGHTMAP_BAKE_LIGHTS, 0)]] StructuredBuffer<BakeLight> u_lights;
[[vk::binding(BINDING_LIGHTMAP_BAKE_SKY, 0)]] TextureCube u_sky;
[[vk::binding(BINDING_LIGHTMAP_BAKE_SKY + BINDING_SAMPLER_OFFSET, 0)]] SamplerState u_sky_sampler;

// The radiance of the sky along @p direction.
float3 sky_radiance(float3 direction)
{
    if (u_params.sky.w > 0.5)
    {
        return u_sky.SampleLevel(u_sky_sampler, direction, 0.0).rgb;
    }
    return u_params.sky.xyz;
}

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

// A direction about @p n, cosine-weighted (Malley's method, over an
// orthonormal basis built from n alone; Duff et al. 2017).
float3 cosine_direction(float3 n, inout uint state)
{
    float u = next_random(state);
    float v = next_random(state);
    float r = sqrt(u);
    float phi = 2.0 * PI * v;
    float sign_z = n.z >= 0.0 ? 1.0 : -1.0;
    float a = -1.0 / (sign_z + n.z);
    float b = n.x * n.y * a;
    float3 t = float3(1.0 + sign_z * n.x * n.x * a, sign_z * b, -sign_z * n.x);
    float3 s = float3(b, sign_z + n.y * n.y * a, -n.y);
    return normalize(t * (r * cos(phi)) + s * (r * sin(phi)) + n * sqrt(max(1.0 - u, 0.0)));
}

// A direction about @p n, its cosine to n distributed as the cosine to the
// power @p exponent (over the same basis as cosine_direction).
float3 lobe_direction(float3 n, float exponent, inout uint state)
{
    float u = next_random(state);
    float v = next_random(state);
    float cosine = pow(max(u, 1e-7), 1.0 / (exponent + 1.0));
    float sine = sqrt(max(1.0 - cosine * cosine, 0.0));
    float phi = 2.0 * PI * v;
    float sign_z = n.z >= 0.0 ? 1.0 : -1.0;
    float a = -1.0 / (sign_z + n.z);
    float b = n.x * n.y * a;
    float3 t = float3(1.0 + sign_z * n.x * n.x * a, sign_z * b, -sign_z * n.x);
    float3 s = float3(b, sign_z + n.y * n.y * a, -n.y);
    return normalize(t * (sine * cos(phi)) + s * (sine * sin(phi)) + n * cosine);
}

float hit_distance(Triangle t, float3 origin, float3 direction)
{
    float3 edge1 = t.b.xyz - t.a.xyz;
    float3 edge2 = t.c.xyz - t.a.xyz;
    float3 p = cross(direction, edge2);
    float determinant = dot(edge1, p);
    if (abs(determinant) < 1e-12)
    {
        return -1.0;
    }
    float inverse = 1.0 / determinant;
    float3 s = origin - t.a.xyz;
    float u = dot(s, p) * inverse;
    if (u < 0.0 || u > 1.0)
    {
        return -1.0;
    }
    float3 q = cross(s, edge1);
    float v = dot(direction, q) * inverse;
    if (v < 0.0 || u + v > 1.0)
    {
        return -1.0;
    }
    return dot(edge2, q) * inverse;
}

bool hits_box(Node node, float3 origin, float3 inverse, float near, float far)
{
    float3 t0 = (node.boundsMin - origin) * inverse;
    float3 t1 = (node.boundsMax - origin) * inverse;
    float3 low = min(t0, t1);
    float3 high = max(t0, t1);
    near = max(near, max(low.x, max(low.y, low.z)));
    far = min(far, min(high.x, min(high.y, high.z)));
    return near <= far;
}

// The nearest triangle the ray meets before @p far, or -1; with
// @p anyHit, the first one found.
int trace(float3 origin, float3 direction, float far, bool anyHit, out float distance)
{
    distance = far;
    int found = -1;
    if (u_params.nodeCount == 0u)
    {
        return found;
    }
    float3 inverse = float3(direction.x != 0.0 ? 1.0 / direction.x : 1e30,
                            direction.y != 0.0 ? 1.0 / direction.y : 1e30,
                            direction.z != 0.0 ? 1.0 / direction.z : 1e30);
    uint stack[STACK_SIZE];
    uint depth = 0u;
    stack[depth++] = 0u;
    while (depth > 0u)
    {
        Node node = u_nodes[stack[--depth]];
        if (!hits_box(node, origin, inverse, 0.0, distance))
        {
            continue;
        }
        uint first = node.first;
        uint count = node.count;
        if (count == 0u)
        {
            if (depth + 2u <= STACK_SIZE)
            {
                stack[depth++] = first + 1u;
                stack[depth++] = first;
            }
            continue;
        }
        for (uint i = first; i < first + count; ++i)
        {
            float t = hit_distance(u_triangles[i], origin, direction);
            if (t > 0.0 && t < distance)
            {
                distance = t;
                found = int(i);
                if (anyHit)
                {
                    return found;
                }
            }
        }
    }
    return found;
}

// A light's range window (include/lights.hlsli's range_window).
float range_window(float dist, float range)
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
float area_light_sample(BakeLight light, float u, float v, float w, out float3 position, out float3 normal)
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

// The direct light of every light reaching the point @p p of normal @p n,
// each through a shadow ray. An area light gives a one-sample estimate,
// from a point on its surface drawn from @p state: its radiance times its
// area, both cosines and the range window (of the distance to its centre,
// as the lit materials window it) over the squared distance, which the
// paths through the texel average into its irradiance.
float3 direct_light(float3 p, float3 n, inout uint state)
{
    float bias = u_params.ray.x;
    float3 total = float3(0.0, 0.0, 0.0);
    for (uint i = 0u; i < u_params.lightCount; ++i)
    {
        BakeLight light = u_lights[i];
        uint type = light.type;
        float3 toLight;
        float far;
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
                continue;
            }
            float dist = sqrt(dist2);
            toLight = offset / dist;
            float emitting = -dot(normal, toLight);
            if (type != LIGHT_TUBE && light.directionOuter.w > 0.5)
            {
                emitting = abs(emitting);
            }
            strength = max(emitting, 0.0) * area / dist2 *
                       range_window(length(light.positionRange.xyz - p), light.positionRange.w);
            // Short of the surface, so geometry drawn at the light's
            // surface (its glowing mesh) does not shadow its own light.
            far = dist * 0.99;
        }
        else
        {
            float3 offset = light.positionRange.xyz - p;
            float dist = length(offset);
            if (dist <= 0.0)
            {
                continue;
            }
            toLight = offset / dist;
            far = dist;
            float3 a = light.attenuationInner.xyz;
            strength = range_window(dist, light.positionRange.w) / max(a.x + a.y * dist + a.z * dist * dist, 1e-6);
            if (type == LIGHT_SPOT)
            {
                strength *= smoothstep(light.directionOuter.w,
                                       light.attenuationInner.w,
                                       dot(-toLight, light.directionOuter.xyz));
            }
        }
        // Negated so a NaN (a degenerate light) is skipped, never summed.
        float facing = dot(n, toLight);
        if (!(facing > 0.0) || !(strength > 0.0))
        {
            continue;
        }
        float distance;
        if (trace(p + n * bias, toLight, far - bias, true, distance) >= 0)
        {
            continue;
        }
        total += light.color.xyz * (strength * facing);
    }
    return total;
}

[numthreads(64, 1, 1)] void cs_main(uint3 id : SV_DispatchThreadID)
{
    uint index = id.x + u_params.texelOffset;
    if (index >= u_params.texelCount)
    {
        return;
    }
    Texel texel = u_texels[index];
    float bias = u_params.ray.x;
    float3 sum = float3(0.0, 0.0, 0.0);
#ifdef BAKE_DISTANCE
    float reach = u_params.ray.y;
    for (uint s = 0u; s < u_params.samplesPerPass; ++s)
    {
        uint state = pcg(u_params.seed ^ pcg(index ^ pcg(u_params.sampleBase + s)));
        float3 direction = lobe_direction(texel.normal.xyz, u_params.ray.z, state);
        float distance;
        trace(texel.position.xyz, direction, reach, false, distance);
        distance = min(distance, reach);
        sum += float3(distance, distance * distance, 0.0);
    }
#else
    for (uint s = 0u; s < u_params.samplesPerPass; ++s)
    {
        uint state = pcg(u_params.seed ^ pcg(index ^ pcg(u_params.sampleBase + s)));
        float3 origin = texel.position.xyz + texel.normal.xyz * bias;
        float3 direction = cosine_direction(texel.normal.xyz, state);
        float3 throughput = float3(1.0, 1.0, 1.0);
        float3 radiance = float3(0.0, 0.0, 0.0);
        for (uint bounce = 0u; bounce <= u_params.bounces; ++bounce)
        {
            float distance;
            int hit = trace(origin, direction, 1e30, false, distance);
            if (hit < 0)
            {
                radiance += throughput * sky_radiance(direction);
                break;
            }
            Triangle surface = u_triangles[hit];
            float3 normal = surface.normal.xyz;
            if (dot(normal, direction) > 0.0)
            {
                normal = -normal;
            }
            float3 p = origin + direction * distance;
            // What the surface sends back along the path: its emission, and
            // the lights' direct light reflected diffusely (albedo over pi).
            radiance += throughput * (surface.emissive.xyz + surface.albedo.xyz / PI * direct_light(p, normal, state));
            if (bounce == u_params.bounces)
            {
                break;
            }
            // A cosine-weighted bounce: the diffuse BRDF and the cosine over
            // the sampling density leave the albedo.
            throughput *= surface.albedo.xyz;
            origin = p + normal * bias;
            direction = cosine_direction(normal, state);
        }
        sum += radiance;
    }
#endif
    float4 held = u_accumulation[index];
    u_accumulation[index] = held + float4(sum, float(u_params.samplesPerPass));
}
#else
[[vk::binding(BINDING_LIGHTMAP_BAKE_OUTPUT, 0)]] RWTexture2D<float4> u_output;

[numthreads(64, 1, 1)] void cs_main(uint3 id : SV_DispatchThreadID)
{
    uint index = id.x + u_params.texelOffset;
    if (index >= u_params.texelCount)
    {
        return;
    }
    float4 held = u_accumulation[index];
    float3 average = held.w > 0.0 ? held.xyz / held.w : float3(0.0, 0.0, 0.0);
    u_output[uint2(index % u_params.width, index / u_params.width)] = float4(average, 1.0);
}
#endif
