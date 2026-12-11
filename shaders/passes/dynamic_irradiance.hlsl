// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// One batch of a dynamic irradiance volume's probes
// (rendering_engine/lighting/dynamic_irradiance.hpp), one workgroup per
// probe, from firstProbe.
//
// Each of the workgroup's RAYS invocations traces one ray from the probe,
// along a direction of an even spread over the sphere (a spherical
// Fibonacci set) turned by a rotation drawn from the frame's seed and the
// probe, through the ray-tracing scene's top-level structure. A ray that
// hits brings back the surface's emission and the direct light of the
// frame's lights at the hit, each tested with a shadow ray, times its
// albedo over pi, the hit's normal the surface's triangle normal turned to
// face the probe; one that misses brings the sky's radiance. A ray's
// distance is its hit's, no further than ray.x.
//
// Then each invocation writes one texel of the probe's two tiles
// (assets/irradiance_volume.hpp): the irradiance texel the cosine-weighted
// average of the rays' radiance about its direction (irradiance over pi),
// the visibility texel the mean and mean squared distance of the rays in a
// lobe of cosine power ray.z about it, each blended over what it held by
// sky.w (0 for a probe updated for the first time). A visibility texel no
// ray's lobe reaches keeps what it held. The borders repeat the texels
// across the octahedron's edges, as the baked tiles' do.

#include "include/ray_tracing_masks.hlsli"
#include "include/traced_lights.hlsli"

struct Params
{
    // The probes' local-to-world pose without scale: three rows of a 3x4.
    float4 probeToWorld[3];
    // The probes along x, y and z, and the page of the array.
    uint4 grid;
    // The box's size and its tiles across (as bits).
    float4 shape;
    // The batch's first probe and count, the frame's seed and the lights.
    uint4 batch;
    // The sky's radiance, and the hysteresis.
    float4 sky;
    // How far a ray reaches, how far a shadow ray starts off its surface
    // and the distance lobe's cosine power.
    float4 ray;
};

// An instance of the ray-tracing scene
// (rendering_engine::ray_tracing_surface).
struct Surface
{
    float4 normalRow0;
    float4 normalRow1;
    float4 normalRow2;
    float3 albedo;
    uint firstTriangle;
    float3 emission;
    uint reflectance;
};

[[vk::binding(0, 0)]] ConstantBuffer<Params> u_params;
[[vk::binding(1, 0)]] RaytracingAccelerationStructure u_scene;
[[vk::binding(2, 0)]] StructuredBuffer<Surface> u_surfaces;
[[vk::binding(3, 0)]] StructuredBuffer<float4> u_normals;
[[vk::binding(4, 0)]] StructuredBuffer<TracedLight> u_lights;
[[vk::binding(5, 0)]] [[vk::image_format("rgba16f")]] RWTexture2DArray<float4> u_probes;

static const uint RAYS = 64u;
static const uint TEXELS = 8u;
static const uint TILE = 10u;

groupshared float4 g_rays[RAYS];
groupshared float3 g_directions[RAYS];
groupshared float4 g_irradiance[TEXELS * TEXELS];
groupshared float2 g_moments[TEXELS * TEXELS];

float3 to_world_direction(float3 d)
{
    return float3(dot(u_params.probeToWorld[0].xyz, d),
                  dot(u_params.probeToWorld[1].xyz, d),
                  dot(u_params.probeToWorld[2].xyz, d));
}

float3 to_world_point(float3 p)
{
    return to_world_direction(p) +
           float3(u_params.probeToWorld[0].w, u_params.probeToWorld[1].w, u_params.probeToWorld[2].w);
}

// Direction @p i of @p n spread evenly over the sphere.
float3 sphere_direction(uint i, uint n)
{
    float z = 1.0 - (2.0 * float(i) + 1.0) / float(n);
    float r = sqrt(max(1.0 - z * z, 0.0));
    float phi = float(i) * 2.39996322972865;
    return float3(r * cos(phi), r * sin(phi), z);
}

// A rotation drawn uniformly from three random numbers, as a unit
// quaternion (xyz, w) (Shoemake's method).
float4 random_rotation(inout uint state)
{
    float u = next_random(state);
    float v = next_random(state) * 2.0 * PI;
    float w = next_random(state) * 2.0 * PI;
    float a = sqrt(1.0 - u);
    float b = sqrt(u);
    return float4(a * sin(v), a * cos(v), b * sin(w), b * cos(w));
}

float3 rotate(float4 q, float3 v)
{
    float3 t = 2.0 * cross(q.xyz, v);
    return v + q.w * t + cross(q.xyz, t);
}

// include/baked_lighting.hlsli's octahedral map, inverted: the direction at
// @p uv from 0 to 1 across a probe's octahedron.
float3 octahedral_direction(float2 uv)
{
    float2 p = uv * 2.0 - 1.0;
    float3 d = float3(p, 1.0 - abs(p.x) - abs(p.y));
    if (d.z < 0.0)
    {
        d.xy = float2((1.0 - abs(p.y)) * (p.x >= 0.0 ? 1.0 : -1.0), (1.0 - abs(p.x)) * (p.y >= 0.0 ? 1.0 : -1.0));
    }
    return normalize(d);
}

// Which interior texel a texel of the tile with its border repeats
// (assets::irradiance_volume's layout).
uint2 interior_of(uint x, uint y)
{
    bool left = x == 0u;
    bool right = x == TILE - 1u;
    bool top = y == 0u;
    bool bottom = y == TILE - 1u;
    if ((left || right) && (top || bottom))
    {
        return uint2(left ? TEXELS - 1u : 0u, top ? TEXELS - 1u : 0u);
    }
    if (top || bottom)
    {
        return uint2(TEXELS - x, top ? 0u : TEXELS - 1u);
    }
    if (left || right)
    {
        return uint2(left ? 0u : TEXELS - 1u, TEXELS - y);
    }
    return uint2(x - 1u, y - 1u);
}

uint2 tile_origin(uint tile, uint tilesAcross)
{
    return uint2(tile % tilesAcross, tile / tilesAcross) * TILE;
}

bool occluded(float3 origin, float3 direction, float far)
{
    RayDesc ray;
    ray.Origin = origin;
    ray.Direction = direction;
    ray.TMin = 0.0;
    ray.TMax = far;
    RayQuery<RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH | RAY_FLAG_FORCE_OPAQUE> query;
    query.TraceRayInline(u_scene, 0, RAY_TRACING_CASTERS, ray);
    while (query.Proceed())
    {
    }
    return query.CommittedStatus() == COMMITTED_TRIANGLE_HIT;
}

[numthreads(64, 1, 1)] void cs_main(uint3 group : SV_GroupID, uint thread : SV_GroupIndex)
{
    uint3 counts = u_params.grid.xyz;
    uint probes = counts.x * counts.y * counts.z;
    uint probe = u_params.batch.x + group.x;
    // The same for the whole workgroup, so its barriers stay uniform.
    if (probe >= probes || group.x >= u_params.batch.y)
    {
        return;
    }
    uint3 cell = uint3(probe % counts.x, (probe / counts.x) % counts.y, probe / (counts.x * counts.y));
    float3 size = u_params.shape.xyz;
    float3 local = -0.5 * size + size * float3(cell) / float3(max(counts, 2u) - 1u);
    float3 origin = to_world_point(local);
    float reach = u_params.ray.x;
    float bias = u_params.ray.y;

    uint state = pcg(u_params.batch.z ^ pcg(probe));
    float4 rotation = random_rotation(state);
    float3 direction = rotate(rotation, sphere_direction(thread, RAYS));
    float3 worldDirection = to_world_direction(direction);

    RayDesc ray;
    ray.Origin = origin;
    ray.Direction = worldDirection;
    ray.TMin = 0.0;
    ray.TMax = reach;
    RayQuery<RAY_FLAG_FORCE_OPAQUE> query;
    query.TraceRayInline(u_scene, 0, RAY_TRACING_CASTERS, ray);
    while (query.Proceed())
    {
    }
    float3 radiance = u_params.sky.xyz;
    float distance = reach;
    if (query.CommittedStatus() == COMMITTED_TRIANGLE_HIT)
    {
        distance = min(query.CommittedRayT(), reach);
        Surface surface = u_surfaces[query.CommittedInstanceID()];
        float3 objectNormal = u_normals[surface.firstTriangle + query.CommittedPrimitiveIndex()].xyz;
        float3 n = float3(dot(surface.normalRow0.xyz, objectNormal),
                          dot(surface.normalRow1.xyz, objectNormal),
                          dot(surface.normalRow2.xyz, objectNormal));
        n = normalize(n);
        if (dot(n, worldDirection) > 0.0)
        {
            n = -n;
        }
        float3 p = origin + worldDirection * query.CommittedRayT();
        uint lightState = pcg(u_params.batch.z ^ pcg(probe * RAYS + thread));
        float3 light = float3(0.0, 0.0, 0.0);
        for (uint i = 0u; i < u_params.batch.w; ++i)
        {
            float3 arriving;
            float3 toLight;
            float far;
            if (traced_light_arriving(u_lights[i], p, n, lightState, arriving, toLight, far) &&
                !occluded(p + n * bias, toLight, far - bias))
            {
                light += arriving;
            }
        }
        radiance = surface.emission + surface.albedo / PI * light;
    }
    g_rays[thread] = float4(radiance, distance);
    g_directions[thread] = direction;
    GroupMemoryBarrierWithGroupSync();

    // This invocation's texel of the two tiles, against what it held.
    uint2 texel = uint2(thread % TEXELS, thread / TEXELS);
    float3 texelDirection = octahedral_direction((float2(texel) + 0.5) / float(TEXELS));
    float3 irradiance = float3(0.0, 0.0, 0.0);
    float irradianceWeight = 0.0;
    float2 moments = float2(0.0, 0.0);
    float momentWeight = 0.0;
    for (uint r = 0u; r < RAYS; ++r)
    {
        float cosine = max(dot(texelDirection, g_directions[r]), 0.0);
        float4 traced_ray = g_rays[r];
        irradiance += traced_ray.rgb * cosine;
        irradianceWeight += cosine;
        float lobe = pow(cosine, u_params.ray.z);
        moments += float2(traced_ray.w, traced_ray.w * traced_ray.w) * lobe;
        momentWeight += lobe;
    }
    uint page = u_params.grid.w;
    uint tilesAcross = max(asuint(u_params.shape.w), 1u);
    uint2 irradianceOrigin = tile_origin(probe * 2u, tilesAcross);
    uint2 momentOrigin = tile_origin(probe * 2u + 1u, tilesAcross);
    float4 heldIrradiance = u_probes[uint3(irradianceOrigin + texel + 1u, page)];
    float4 heldMoments = u_probes[uint3(momentOrigin + texel + 1u, page)];
    float hysteresis = u_params.sky.w;
    float3 traced = irradianceWeight > 0.0 ? irradiance / irradianceWeight : float3(0.0, 0.0, 0.0);
    float2 measured = momentWeight > 1e-4 ? moments / momentWeight : (hysteresis > 0.0 ? heldMoments.xy
                                                                                       : float2(reach, reach * reach));
    g_irradiance[thread] = float4(lerp(traced, heldIrradiance.rgb, hysteresis), 1.0);
    g_moments[thread] = lerp(measured, heldMoments.xy, hysteresis);
    GroupMemoryBarrierWithGroupSync();

    for (uint k = thread; k < TILE * TILE; k += RAYS)
    {
        uint2 at = uint2(k % TILE, k / TILE);
        uint2 from = interior_of(at.x, at.y);
        uint source = from.y * TEXELS + from.x;
        u_probes[uint3(irradianceOrigin + at, page)] = g_irradiance[source];
        u_probes[uint3(momentOrigin + at, page)] = float4(g_moments[source], 0.0, 1.0);
    }
}
