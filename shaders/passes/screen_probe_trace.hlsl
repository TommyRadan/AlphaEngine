// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// Traces the screen probes of dynamic global illumination
// (rendering_engine/lighting/screen_probes.hpp, whose CPU twins these are):
// one workgroup a probe, dispatched as the grid of probes, one invocation a
// ray. The probe stands on the surface at its tile's centre in the depth
// pre-pass's depth, with the surface target's normal; each ray leaves it
// along a spherical Fibonacci direction turned by the frame's rotation,
// through the ray-tracing scene, and brings back the radiance the surface cache holds where it hit
// (include/surface_cache_lookup.hlsli), the hit surface's own emission and
// albedo under the ambient where the cache holds none, or the ambient where
// it hit nothing. The rays' radiance is projected on the order-one
// spherical harmonics and blended into the probe's harmonics of the frame
// before. A tile with no surface at its centre writes an empty probe.
//
// Compiled with AE_SCREEN_PROBE_FIELD, for a device without ray queries, the
// rays are sphere traced through the global distance field instead
// (include/global_distance_field.hlsli): a hit's proxy is the one the
// field's instance texture names at the hit's cell, its normal the field's
// gradient, and where the surface cache holds no card for it the hit takes
// the ambient times a neutral albedo.

#include "include/bindings.hlsli"
#include "include/coordinates.hlsli"
#include "include/depth_utils.hlsli"
#include "include/global_distance_field_layout.hlsli"
#include "include/surface_cache_records.hlsli"
#include "include/surface_target.hlsli"

static const uint PROBE_SPACING = 16u;
static const uint RAYS = 64u;
static const float PI = 3.14159265;
static const float HISTORY_WEIGHT = 0.9;

struct ProbeParams
{
    // The camera's unjittered inverse view-projection and its view.
    float4x4 inverseViewProjection;
    float4x4 view;
    // The frame's rotation of the ray directions.
    float4x4 rotation;
    // xy the probes across and down, zw the view's pixels.
    uint4 grid;
    // rgb the ambient radiance a ray that hits nothing brings back,
    // w 1 where the environment's irradiance adds to it.
    float4 sky;
    // x 1 while the probes of the frame before may be read, y the instance
    // records the trace through the field may read.
    float4 history;
    // The global distance field's levels, which the field's trace reads.
    GlobalDistanceFieldParams field;
};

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

// A probe: its harmonics per channel and, in w of the last, its view depth
// (0 for no probe).
struct Probe
{
    float4 red;
    float4 green;
    float4 blue;
    float4 depth;
};

[[vk::binding(0, 0)]] ConstantBuffer<ProbeParams> u_params;
[[vk::binding(1, 0)]] Texture2D<float4> sceneDepth;
[[vk::binding(2, 0)]] Texture2D<float4> surfaceTarget;
#ifdef AE_SCREEN_PROBE_FIELD
[[vk::binding(13, 0)]] Texture3D<float> gdf_level0;
[[vk::binding(14, 0)]] Texture3D<float> gdf_level1;
[[vk::binding(15, 0)]] Texture3D<float> gdf_level2;
[[vk::binding(16, 0)]] Texture3D<float> gdf_level3;
[[vk::binding(17, 0)]] Texture3D<uint> gdf_instance0;
[[vk::binding(18, 0)]] Texture3D<uint> gdf_instance1;
[[vk::binding(19, 0)]] Texture3D<uint> gdf_instance2;
[[vk::binding(20, 0)]] Texture3D<uint> gdf_instance3;
#define u_gdf u_params.field
#define GDF_INSTANCES
#include "include/global_distance_field.hlsli"
#else
#include "include/ray_tracing_masks.hlsli"
[[vk::binding(3, 0)]] RaytracingAccelerationStructure u_scene;
[[vk::binding(4, 0)]] StructuredBuffer<Surface> u_surfaces;
[[vk::binding(5, 0)]] StructuredBuffer<float4> u_normals;
#endif
[[vk::binding(6, 0)]] StructuredBuffer<InstanceRecord> surfaceInstances;
[[vk::binding(7, 0)]] StructuredBuffer<CardRecord> surfaceCards;
[[vk::binding(8, 0)]] Texture2D<float4> cacheNormalDepth;
[[vk::binding(9, 0)]] Texture2D<float4> cacheRadiance;
[[vk::binding(10, 0)]] StructuredBuffer<Probe> u_history;
[[vk::binding(11, 0)]] RWStructuredBuffer<Probe> u_probes;
[[vk::binding(12, 0)]] TextureCube environmentIrradiance;
[[vk::binding(12 + BINDING_SAMPLER_OFFSET, 0)]] SamplerState environmentIrradiance_sampler;

#include "include/surface_cache_lookup.hlsli"

groupshared float4 g_rays[RAYS];
groupshared float3 g_directions[RAYS];

// rendering_engine::screen_probe_direction.
float3 fibonacci_direction(uint index, uint count)
{
    float z = 1.0 - (2.0 * float(index) + 1.0) / float(count);
    float r = sqrt(max(0.0, 1.0 - z * z));
    float phi = float(index) * 2.39996323;
    return float3(r * cos(phi), r * sin(phi), z);
}

// rendering_engine::screen_probe_basis.
float4 sh_basis(float3 d)
{
    return float4(0.282095, 0.488603 * d.y, 0.488603 * d.z, 0.488603 * d.x);
}

// The ambient light arriving along (or, for a surface, about) direction d:
// the ambient lights and the environment's irradiance, as the lit materials
// take them.
float3 ambient_along(float3 d)
{
    float3 ambient = u_params.sky.rgb;
    if (u_params.sky.w > 0.5)
    {
        ambient += environmentIrradiance.SampleLevel(environmentIrradiance_sampler, d, 0.0).rgb;
    }
    return ambient;
}

float view_depth(float3 p)
{
    return abs(mul(u_params.view, float4(p, 1.0)).z);
}

#ifdef AE_SCREEN_PROBE_FIELD
// The albedo a hit the surface cache holds no card for is lit with.
static const float FIELD_FALLBACK_ALBEDO = 0.5;
// The most steps a ray takes through the field.
static const uint FIELD_STEPS = 64u;

// The radiance a ray from surface point p (normal n) along direction brings
// back, sphere traced through the global distance field.
float3 field_ray_radiance(float3 p, float3 n, float3 direction)
{
    uint level;
    global_distance(p, level);
    if (level >= GDF_LEVELS)
    {
        return ambient_along(direction);
    }
    // Off the surface by two of its level's cells, which the field cannot
    // tell apart from it.
    float cell = u_gdf.windows[level].w;
    float3 origin = p + n * (2.0 * cell);
    float t = 0.0;
    for (uint step = 0u; step < FIELD_STEPS; ++step)
    {
        float3 q = origin + direction * t;
        uint at;
        float d = global_distance(q, at);
        if (at >= GDF_LEVELS)
        {
            break;
        }
        float voxel = u_gdf.windows[at].w;
        if (d < 0.25 * voxel)
        {
            float3 worldNormal = global_distance_normal(q, at);
            // Onto the surface along the gradient, as near as the field
            // tells it.
            q -= worldNormal * d;
            uint proxy = global_distance_instance(q, at);
            if (proxy != 0u && float(proxy) <= u_params.history.y)
            {
                InstanceRecord record = surfaceInstances[proxy - 1u];
                // The world normal into the mesh's object space, as a
                // rotation and a uniform scale carry it.
                float3 objectNormal = normalize(mul((float3x3)record.worldToObject, worldNormal));
                float3 cached;
                if (surface_cache_radiance(proxy - 1u, q, objectNormal, voxel, cached))
                {
                    return cached;
                }
            }
            return FIELD_FALLBACK_ALBEDO * ambient_along(worldNormal);
        }
        t += max(d, 0.25 * voxel);
    }
    return ambient_along(direction);
}
#endif

[numthreads(RAYS, 1, 1)]
void cs_main(uint3 group : SV_GroupID, uint thread : SV_GroupIndex)
{
    uint2 grid = u_params.grid.xy;
    uint probeIndex = group.y * grid.x + group.x;
    uint2 size = u_params.grid.zw;
    uint2 cell = uint2(probeIndex % grid.x, probeIndex / grid.x);
    // rendering_engine::screen_probe_pixel.
    uint2 pixel = min(cell * PROBE_SPACING + PROBE_SPACING / 2u, size - 1u);
    float depth = sceneDepth.Load(int3(pixel, 0)).r;
    float4 surface = surfaceTarget.Load(int3(pixel, 0));
    if (depth_is_background(depth) || surface.w < 0.5)
    {
        if (thread == 0u)
        {
            Probe empty;
            empty.red = float4(0.0, 0.0, 0.0, 0.0);
            empty.green = float4(0.0, 0.0, 0.0, 0.0);
            empty.blue = float4(0.0, 0.0, 0.0, 0.0);
            empty.depth = float4(0.0, 0.0, 0.0, 0.0);
            u_probes[probeIndex] = empty;
        }
        return;
    }
    float2 uv = (float2(pixel) + 0.5) / float2(size);
    float3 p = unproject_point(u_params.inverseViewProjection, uv_to_ndc(uv), depth);
    float3 n = surface_normal_decode(surface.xy);
    float probeDepth = view_depth(p);
    float3 origin = p + n * (0.02 + 0.005 * probeDepth);

    float3 direction = mul((float3x3)u_params.rotation, fibonacci_direction(thread, RAYS));
#ifdef AE_SCREEN_PROBE_FIELD
    float3 radiance = field_ray_radiance(p, n, direction);
#else
    RayDesc ray;
    ray.Origin = origin;
    ray.Direction = direction;
    ray.TMin = 0.0;
    ray.TMax = 1000.0;
    RayQuery<RAY_FLAG_FORCE_OPAQUE> query;
    query.TraceRayInline(u_scene, 0, RAY_TRACING_CASTERS, ray);
    while (query.Proceed())
    {
    }
    float3 radiance = ambient_along(direction);
    if (query.CommittedStatus() == COMMITTED_TRIANGLE_HIT)
    {
        uint instance = query.CommittedInstanceID();
        Surface hit = u_surfaces[instance];
        float3 objectNormal = normalize(u_normals[hit.firstTriangle + query.CommittedPrimitiveIndex()].xyz);
        float3 worldNormal = normalize(float3(dot(hit.normalRow0.xyz, objectNormal),
                                              dot(hit.normalRow1.xyz, objectNormal),
                                              dot(hit.normalRow2.xyz, objectNormal)));
        // The side the ray came from.
        if (dot(worldNormal, direction) > 0.0)
        {
            objectNormal = -objectNormal;
            worldNormal = -worldNormal;
        }
        float3 q = origin + direction * query.CommittedRayT();
        float3 cached;
        if (surface_cache_radiance(instance, q, objectNormal, 0.0, cached))
        {
            radiance = cached;
        }
        else
        {
            radiance = hit.emission + hit.albedo * ambient_along(worldNormal);
        }
    }
#endif
    g_rays[thread] = float4(radiance, 0.0);
    g_directions[thread] = direction;
    GroupMemoryBarrierWithGroupSync();

    if (thread != 0u)
    {
        return;
    }
    // The rays' harmonics: 4 pi over the rays times each ray's radiance
    // times the basis in its direction.
    float4 red = float4(0.0, 0.0, 0.0, 0.0);
    float4 green = float4(0.0, 0.0, 0.0, 0.0);
    float4 blue = float4(0.0, 0.0, 0.0, 0.0);
    for (uint i = 0u; i < RAYS; ++i)
    {
        float4 basis = sh_basis(g_directions[i]);
        red += basis * g_rays[i].r;
        green += basis * g_rays[i].g;
        blue += basis * g_rays[i].b;
    }
    float scale = 4.0 * PI / float(RAYS);
    Probe probe;
    probe.red = red * scale;
    probe.green = green * scale;
    probe.blue = blue * scale;
    probe.depth = float4(probeDepth, 0.0, 0.0, 1.0);

    // rendering_engine::screen_probe_blend, with the probe of the frame
    // before where it stood at about the same depth.
    if (u_params.history.x > 0.5)
    {
        Probe history = u_history[probeIndex];
        float tolerance = max(0.1 * probeDepth, 1e-4);
        if (history.depth.w > 0.5 && abs(history.depth.x - probeDepth) < tolerance)
        {
            probe.red = lerp(probe.red, history.red, HISTORY_WEIGHT);
            probe.green = lerp(probe.green, history.green, HISTORY_WEIGHT);
            probe.blue = lerp(probe.blue, history.blue, HISTORY_WEIGHT);
        }
    }
    u_probes[probeIndex] = probe;
}
