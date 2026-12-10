// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// Volumetric fog, stage 1 of 3 (volumetric_fog_pass): the raymarch, drawn
// over the shared fullscreen triangle into a half-resolution rgba16f
// target. Each texel stands for one full-resolution scene pixel (the
// first of its 2x2 block, whose depth the upsample reads back): it
// reconstructs that pixel's world position from the scene depth through
// the jittered inverse view-projection the depth was rasterised with,
// then marches the medium from the camera toward it, stopping at the
// max distance, in a fixed number of steps. It writes the light
// scattered toward the camera along the ray in rgb and the ray's
// transmittance in a; the composite blends scene * a + rgb.
//
// The medium is the scene's exponential height fog (density
// u_frame.fogParams.w at reference height heightFogParams.y, falling off
// by heightFogParams.x per world unit of +Z), times the volumetric
// density scale, with a white albedo: every point scatters as much as it
// extinguishes. The light a step scatters toward the camera sums
//   - the ambient term, isotropic, so the phase integrates out to 1;
//   - every directional light through a Henyey-Greenstein phase, shadowed
//     by one hardware-compared tap of the cascade covering the step, so
//     the caster's occluders cut light shafts out of the medium;
//   - the first few point and spot lights, with the lit materials'
//     range / cone attenuation and one tap of their shadow maps, and the
//     first few area lights, each as a point at its centre.
// Each step integrates that light over its segment in closed form
// (Hillaire 2015, "Physically Based and Unified Volumetric Rendering in
// Frostbite"), so thick fog stays energy conserving at a coarse step.
//
// The march start is offset by an interleaved-gradient-noise fraction of
// a step, per texel and, while temporal AA runs, per frame: the banding
// a low step count produces becomes fine noise the TAA resolve averages.
//
// Beside the height fog it marches the view's sparse volumes
// (volumes/packed_volumes.hpp): NanoVDB grids read through PNanoVDB from one
// buffer of 32-bit words, and the nearest simulated fluid, its density and
// heat read from a 3D texture, each placed in render space by its record's
// matrix. Where the ray crosses a volume's box it steps through it in at
// least its share of the volume steps and no finer than its smallest voxel,
// and jumps the empty stretches between media. A volume's density times its
// scale extinguishes, its albedo of that scatters the same lights the fog
// does, the sun's dimmed by a short march toward it through the volumes,
// and its temperature, where it has a grid of one, glows along a blackbody
// curve (volume_emission). With no volume the march is the fog's alone.

#include "include/bindings.hlsli"
#include "include/constants.hlsli"
#include "include/coordinates.hlsli"
#include "include/lights.hlsli"
#include "include/per_frame.hlsli"
#include "include/shadows.hlsli"
#include "include/texture_size.hlsli"
#include "include/fullscreen.hlsli"

// std140, 96 bytes, mirroring volumetric_fog_pass's params block (shared
// with the upsample stage, which declares the same layout):
//     0   float4 medium             x density scale (0: no height fog),
//                                 y anisotropy g, z max distance,
//                                 w intensity
//    16   float4 march              x step count, y noise frame offset,
//                                 z the volumes' count, w the steps a
//                                 ray takes through a volume
//    32   float4x4 inverseProjection  the camera's unjittered inverse
//                                 projection (the upsample's depth
//                                 linearisation; unused here)
struct VolumetricFog
{
    float4 medium;
    float4 march;
    float4x4 inverseProjection;
};

[[vk::binding(BINDING_VOLUMETRIC_FOG_PARAMS, 1)]] ConstantBuffer<VolumetricFog> u_fog;

[[vk::binding(BINDING_VOLUMETRIC_FOG_DEPTH, 1)]] Texture2D sceneDepth;
[[vk::binding(BINDING_VOLUMETRIC_FOG_DEPTH + BINDING_SAMPLER_OFFSET, 1)]] SamplerState sceneDepth_sampler;

#define PNANOVDB_HLSL
#define PNANOVDB_ADDRESS_32
#include "vendor/pnanovdb/PNanoVDB.h"

// std430, 144 bytes, mirroring rendering_engine::gpu_volume.
struct VolumeRecord
{
    // Render space to the grids' world space.
    float4x4 toGrid;
    // xyz the density grid's active bounds in its world space; the mins' w
    // the density scale, the maxes' w the shortest step, a voxel.
    float4 boundsMin;
    float4 boundsMax;
    // rgb the albedo, w the emission strength at 1500 K.
    float4 albedo;
    // x kelvin per temperature value, y kelvin at 0.
    float4 temperature;
    // x the density grid's byte offset, y the temperature grid's or ~0.
    uint4 grids;
};

[[vk::binding(BINDING_VOLUMETRIC_FOG_VOLUMES, 1)]] StructuredBuffer<VolumeRecord> volumes;
[[vk::binding(BINDING_VOLUMETRIC_FOG_VOLUME_GRIDS, 1)]] StructuredBuffer<uint> volumeGrids;
// The density (x) and heat (y, kelvin over the ambient) of the simulated
// fluid the view marches, whose record names VOLUME_FLUID for its grids.
[[vk::binding(BINDING_VOLUMETRIC_FOG_FLUID, 1)]] Texture3D fluidScalars;
[[vk::binding(BINDING_VOLUMETRIC_FOG_FLUID + BINDING_SAMPLER_OFFSET, 1)]] SamplerState fluidScalars_sampler;

// Bounds that keep a pixel's cost fixed however many lights the scene
// has: only the first few point, spot and area lights scatter into the fog.
// Every directional light does (the block holds at most four).
static const int FOG_MAX_POINT_LIGHTS = 4;
static const int FOG_MAX_SPOT_LIGHTS = 4;
static const int FOG_MAX_AREA_LIGHTS = 4;
static const int FOG_MAX_STEPS = 128;
static const int VOLUME_MAX_RECORDS = 8;
static const int VOLUME_MAX_ITERATIONS = 256;
static const int VOLUME_SHADOW_STEPS = 6;
static const uint VOLUME_NO_GRID = 0xffffffffu;
static const uint VOLUME_FLUID = 0xfffffffeu;

// Interleaved gradient noise (Jimenez 2014) in [0, 1): neighbouring
// pixels differ strongly, so a step offset drawn from it dithers the
// banding into a fine pattern. The frame offset shifts the pattern so
// consecutive frames land on different offsets for TAA to average.
float interleaved_gradient_noise(float2 pixel, float frame)
{
    pixel += 5.588238 * frame;
    return frac(52.9829189 * frac(dot(pixel, float2(0.06711056, 0.00583715))));
}

// Henyey-Greenstein phase function, normalised over the sphere, for the
// cosine of the angle the light turns through to reach the camera
// (dot(L, rayDir), L toward the light, rayDir away from the camera).
float henyey_greenstein(float cosTheta, float g)
{
    float g2 = g * g;
    float denom = max(1.0 + g2 - 2.0 * g * cosTheta, 1e-4);
    return (1.0 - g2) / (4.0 * PI * denom * sqrt(denom));
}

// The medium's extinction coefficient at p: the height fog's density
// profile times the volumetric density scale. The exponent is capped so
// a point far below the reference height stays finite (it is opaque
// either way).
float fog_density(float3 p)
{
    float heightDensity = u_frame.fogParams.w;
    float falloff = u_frame.heightFogParams.x;
    float referenceHeight = u_frame.heightFogParams.y;
    return u_fog.medium.x * heightDensity * exp(min(-falloff * (p.z - referenceHeight), 60.0));
}

// The trilinear blend of the eight voxels of the float grid at gridOffset
// around the point of its world space gridWorld, the shader twin of
// assets::sample_volume_world.
float volume_grid_sample(uint gridOffset, float3 gridWorld)
{
    pnanovdb_grid_handle_t grid;
    grid.address.byte_offset = gridOffset;
    float3 index = pnanovdb_grid_world_to_indexf(volumeGrids, grid, gridWorld);
    pnanovdb_root_handle_t root = pnanovdb_tree_get_root(volumeGrids, pnanovdb_grid_get_tree(volumeGrids, grid));
    pnanovdb_readaccessor_t accessor;
    pnanovdb_readaccessor_init(accessor, root);
    float3 base = floor(index);
    float3 f = index - base;
    int3 b = int3(base);
    float corner[8];
    for (int c = 0; c < 8; ++c)
    {
        int3 ijk = b + int3(c & 1, (c >> 1) & 1, (c >> 2) & 1);
        pnanovdb_address_t address =
            pnanovdb_readaccessor_get_value_address(PNANOVDB_GRID_TYPE_FLOAT, volumeGrids, accessor, ijk);
        corner[c] = pnanovdb_read_float(volumeGrids, address);
    }
    float x00 = lerp(corner[0], corner[1], f.x);
    float x10 = lerp(corner[2], corner[3], f.x);
    float x01 = lerp(corner[4], corner[5], f.x);
    float x11 = lerp(corner[6], corner[7], f.x);
    return lerp(lerp(x00, x10, f.y), lerp(x01, x11, f.y), f.z);
}

// Where the ray origin + t * dir, t in [0, maxT], lies inside volume v's
// box: the span of t, empty (x >= y) when it misses.
float2 volume_span(VolumeRecord v, float3 origin, float3 dir, float maxT)
{
    float3 o = mul(v.toGrid, float4(origin, 1.0)).xyz;
    float3 d = mul(v.toGrid, float4(dir, 0.0)).xyz;
    d = select(abs(d) < 1e-12, (float3)(1e-12), d);
    float3 t0 = (v.boundsMin.xyz - o) / d;
    float3 t1 = (v.boundsMax.xyz - o) / d;
    float3 near = min(t0, t1);
    float3 far = max(t0, t1);
    return float2(max(max(near.x, near.y), max(near.z, 0.0)), min(min(far.x, far.y), min(far.z, maxT)));
}

// Volume v's extinction coefficient at the render-space point p, and the
// grid-space point it was read at.
float volume_density(VolumeRecord v, float3 p, out float3 gridPoint)
{
    gridPoint = mul(v.toGrid, float4(p, 1.0)).xyz;
    if (any(gridPoint < v.boundsMin.xyz) || any(gridPoint > v.boundsMax.xyz))
    {
        return 0.0;
    }
    if (v.grids.x == VOLUME_FLUID)
    {
        float3 uvw = (gridPoint - v.boundsMin.xyz) / max(v.boundsMax.xyz - v.boundsMin.xyz, (float3)(1e-6));
        return max(fluidScalars.SampleLevel(fluidScalars_sampler, uvw, 0.0).x, 0.0) * v.boundsMin.w;
    }
    return max(volume_grid_sample(v.grids.x, gridPoint), 0.0) * v.boundsMin.w;
}

// Volume v's temperature in kelvin at the grid-space point gridPoint.
float volume_kelvin(VolumeRecord v, float3 gridPoint)
{
    float value;
    if (v.grids.y == VOLUME_FLUID)
    {
        float3 uvw = (gridPoint - v.boundsMin.xyz) / max(v.boundsMax.xyz - v.boundsMin.xyz, (float3)(1e-6));
        value = fluidScalars.SampleLevel(fluidScalars_sampler, uvw, 0.0).y;
    }
    else
    {
        value = volume_grid_sample(v.grids.y, gridPoint);
    }
    return value * v.temperature.x + v.temperature.y;
}

// The linear Rec. 709 colour of a blackbody, of luminance 1: Kim et al.'s
// fit of the Planckian locus. The twin of rendering_engine::blackbody_color.
float3 blackbody_color(float kelvin)
{
    float t = clamp(kelvin, 1667.0, 25000.0);
    float t1 = 1.0e3 / t;
    float t2 = t1 * t1;
    float t3 = t2 * t1;
    float x = t <= 4000.0 ? -0.2661239 * t3 - 0.2343589 * t2 + 0.8776956 * t1 + 0.179910
                          : -3.0258469 * t3 + 2.1070379 * t2 + 0.2226347 * t1 + 0.240390;
    float x2 = x * x;
    float x3 = x2 * x;
    float y;
    if (t <= 2222.0)
    {
        y = -1.1063814 * x3 - 1.34811020 * x2 + 2.18555832 * x - 0.20219683;
    }
    else if (t <= 4000.0)
    {
        y = -0.9549476 * x3 - 1.37418593 * x2 + 2.09137015 * x - 0.16748867;
    }
    else
    {
        y = 3.0817580 * x3 - 5.87338670 * x2 + 3.75112997 * x - 0.37001483;
    }
    float X = x / y;
    float Z = (1.0 - x - y) / y;
    float3 rgb = max(float3(3.2404542 * X - 1.5371385 - 0.4985314 * Z,
                            -0.9692660 * X + 1.8760108 + 0.0415560 * Z,
                            0.0556434 * X - 0.2040259 + 1.0572252 * Z),
                     (float3)(0.0));
    return rgb / max(dot(rgb, float3(0.2126, 0.7152, 0.0722)), 1e-6);
}

// The light a volume emits per world unit at kelvin, for a strength at
// 1500 K: the twin of rendering_engine::volume_emission.
float3 volume_emission(float kelvin, float strength)
{
    if (!(kelvin > 798.0) || !(strength > 0.0))
    {
        return (float3)(0.0);
    }
    float relative = kelvin / 1500.0;
    float glow = min((kelvin - 798.0) / 200.0, 1.0);
    return blackbody_color(kelvin) * (strength * relative * relative * relative * relative * glow);
}

// The share of the sun's light that reaches p through the volumes: a short
// march toward it through each box the way crosses.
float volume_sun_transmittance(float3 p, float3 towardSun, int count)
{
    float opticalDepth = 0.0;
    for (int v = 0; v < count; ++v)
    {
        VolumeRecord record = volumes[v];
        float2 span = volume_span(record, p, towardSun, 1.0e30);
        if (span.y <= span.x)
        {
            continue;
        }
        float stepLength = (span.y - span.x) / float(VOLUME_SHADOW_STEPS);
        for (int s = 0; s < VOLUME_SHADOW_STEPS; ++s)
        {
            float3 gridPoint;
            opticalDepth += volume_density(record, p + towardSun * (span.x + (float(s) + 0.5) * stepLength),
                                           gridPoint) *
                            stepLength;
        }
    }
    return exp(-opticalDepth);
}

// The directional caster's shadow at a point in the medium: one
// hardware-compared (bilinear PCF) tap of the virtual shadow map's level or
// the cascade covering it. There
// is no surface, so no slope-scaled receiver bias; the cascade's constant
// bias alone keeps a point on an occluder from shadowing itself. The
// march jitter and the TAA resolve stand in for a wider kernel.
float volume_directional_shadow(float3 p, int lightIndex)
{
    if (virtual_shadow_active())
    {
        return lightIndex == int(virtual_shadow[0].z) ? virtual_shadow_filtered(p, 0.0, 1) : 1.0;
    }
    if (u_shadow.params.x == 0.0 || lightIndex != int(u_shadow.params.z))
    {
        return 1.0;
    }
    int count = clamp(int(u_shadow.params.y), 1, SHADOW_MAX_CASCADES);
    float viewDepth = -mul(u_frame.viewMatrix, float4(p, 1.0)).z;
    int cascade = count - 1;
    for (int i = 0; i < count - 1; ++i)
    {
        if (viewDepth <= u_shadow.splitDepths[i])
        {
            cascade = i;
            break;
        }
    }
    float4 lightClip = mul(u_shadow.lightViewProj[cascade], float4(p, 1.0));
    // NDC xy in [-1, 1] -> map UV; the depth is already in [0, 1].
    float3 proj = lightClip.xyz / lightClip.w;
    proj.xy = ndc_to_uv(proj.xy);
    if (proj.z > 1.0 || proj.x < 0.0 || proj.x > 1.0 || proj.y < 0.0 || proj.y > 1.0)
    {
        return 1.0;
    }
    float reference = proj.z - u_shadow.cascadeBias[cascade];
    return shadowMap_texture.SampleCmpLevelZero(shadowMap_sampler, float3(proj.xy, float(cascade)), reference);
}

// A point light's shadow at a point in the medium: one tap of the virtual
// shadow map's face or the tile of the cube face the point lies in, when the
// light has faces or tiles.
float volume_point_shadow(float3 p, LocalLight source)
{
    int firstTile = local_shadow_tile(source);
    float3 toPoint = p - source.position.xyz;
    if (firstTile < -1)
    {
        return virtual_face_shadow(-2 - firstTile + point_shadow_face(toPoint), p, 0.0, 0);
    }
    if (firstTile < 0)
    {
        return 1.0;
    }
    ShadowTile tile = shadow_tiles[firstTile + point_shadow_face(toPoint)];
    float3 a = abs(toPoint);
    if (max(a.x, max(a.y, a.z)) >= tile.params.z)
    {
        return 1.0;
    }
    float3 coord = shadow_tile_coord(tile, p);
    if (coord.z > 1.0)
    {
        return 1.0;
    }
    return coord.z - tile.params.x > shadow_atlas_depth(tile, coord.xy) ? 0.0 : 1.0;
}

// A spot light's shadow at a point in the medium: one tap of its face of the
// virtual shadow map or its tile of the shadow atlas, when it has one. Only reached for points inside the
// cone (the caller skips zero cone attenuation first), so the point is in
// front of the light and the divide is safe.
float volume_spot_shadow(float3 p, LocalLight source)
{
    int tileIndex = local_shadow_tile(source);
    if (tileIndex < -1)
    {
        return virtual_face_shadow(-2 - tileIndex, p, 0.0, 0);
    }
    if (tileIndex < 0)
    {
        return 1.0;
    }
    ShadowTile tile = shadow_tiles[tileIndex];
    float3 coord = shadow_tile_coord(tile, p);
    if (coord.z > 1.0)
    {
        return 1.0;
    }
    return coord.z - tile.params.x > shadow_atlas_depth(tile, coord.xy) ? 0.0 : 1.0;
}

// Light scattered toward the camera per unit of scattering coefficient
// at p, for a ray travelling along rayDir; sunThrough is the share of the
// first directional light the volumes let through to p.
float3 in_scattered_light(float3 p, float3 rayDir, float g, float sunThrough)
{
    float3 light = u_lights.ambient.rgb;

    for (int i = 0; i < u_lights.counts.x; ++i)
    {
        float3 L = normalize(-u_lights.directional[i].direction.xyz);
        float phase = henyey_greenstein(dot(L, rayDir), g);
        // Through any coloured glass between the light and the point.
        float3 radiance = directional_light_color(i, p) * directional_shadow_transmittance(p, i);
        light += radiance * phase * volume_directional_shadow(p, i) * (i == 0 ? sunThrough : 1.0);
    }

    int pointCount = min(u_lights.counts.y, FOG_MAX_POINT_LIGHTS);
    for (int i = 0; i < pointCount; ++i)
    {
        LocalLight source = point_light(i);
        float3 toLight = source.position.xyz - p;
        float dist = length(toLight);
        float3 L = toLight / max(dist, 0.0001);
        float atten = point_attenuation(source, L, dist);
        if (atten <= 0.0)
        {
            continue;
        }
        float phase = henyey_greenstein(dot(L, rayDir), g);
        light += local_light_color(source, L, false) * atten * phase * volume_point_shadow(p, source);
    }

    int spotCount = min(u_lights.counts.z, FOG_MAX_SPOT_LIGHTS);
    for (int i = 0; i < spotCount; ++i)
    {
        LocalLight source = spot_light(i);
        float3 toLight = source.position.xyz - p;
        float dist = length(toLight);
        float3 L = toLight / max(dist, 0.0001);
        float atten = spot_attenuation(source, L, dist);
        if (atten <= 0.0)
        {
            continue;
        }
        float phase = henyey_greenstein(dot(L, rayDir), g);
        light += local_light_color(source, L, true) * atten * phase * volume_spot_shadow(p, source);
    }

    // An area light scatters as a point at its centre giving its full
    // power: its radiance times the area it shows the sample over the
    // squared distance, windowed by its range: a rect's or a disc's face
    // seen at the angle to it, a tube's outline across its axis and its
    // caps. It casts no shadow.
    int areaCount = min(u_lights.counts.w, FOG_MAX_AREA_LIGHTS);
    for (int i = 0; i < areaCount; ++i)
    {
        LocalLight source = area_light(i);
        float3 toLight = source.position.xyz - p;
        float dist = length(toLight);
        float window = range_window(dist, source.attenuation.x);
        if (window <= 0.0)
        {
            continue;
        }
        float3 L = toLight / max(dist, 0.0001);
        float shown;
        if (source.cone.w > 1.5)
        {
            float3 axis = source.direction.xyz;
            float halfLength = length(axis);
            float radius = source.cone.x;
            float across = length(cross(L, axis / max(halfLength, 1e-12)));
            shown = 4.0 * halfLength * radius * across + PI * radius * radius;
        }
        else
        {
            float3 face = cross(source.direction.xyz, source.cone.xyz);
            float faceLength = length(face);
            float area = source.cone.w > 0.5 ? PI * faceLength : 4.0 * faceLength;
            float facing = dot(-L, face / max(faceLength, 1e-12));
            facing = source.direction.w > 0.5 ? abs(facing) : max(facing, 0.0);
            shown = area * facing;
        }
        float phase = henyey_greenstein(dot(L, rayDir), g);
        light += source.color.rgb * (shown / max(dist * dist, 1e-4)) * window * phase;
    }

    return light;
}

// The march through the height fog and the view's volumes together: a
// step at a time, each the finest of the media at its start and ending at
// the next place a medium begins or ends, the empty stretches between
// media jumped. Returns the scattered light and the transmittance as
// ps_main does.
float4 march_with_volumes(float3 origin,
                          float3 rayDir,
                          float sceneDistance,
                          float marchDistance,
                          float fogStep,
                          float offset,
                          float g,
                          int volumeCount)
{
    float fogEnd = u_fog.medium.x > 0.0 ? marchDistance : 0.0;
    float end = fogEnd;
    float2 spans[VOLUME_MAX_RECORDS];
    for (int v = 0; v < VOLUME_MAX_RECORDS; ++v)
    {
        spans[v] = float2(0.0, 0.0);
        if (v < volumeCount)
        {
            spans[v] = volume_span(volumes[v], origin, rayDir, sceneDistance);
            if (spans[v].y > spans[v].x)
            {
                end = max(end, spans[v].y);
            }
        }
    }
    int volumeSteps = max(int(u_fog.march.w), 1);
    bool sunShadowed = u_lights.counts.x > 0;
    float3 towardSun = sunShadowed ? normalize(-u_lights.directional[0].direction.xyz) : float3(0.0, 0.0, 1.0);

    float3 scattered = ((float3)(0.0));
    float transmittance = 1.0;
    float t = 0.0;
    for (int i = 0; i < VOLUME_MAX_ITERATIONS && t < end && transmittance > 1e-3; ++i)
    {
        float stepLength = t < fogEnd ? fogStep : 1.0e30;
        float next = t < fogEnd ? fogEnd : end;
        bool inside = false;
        for (int v = 0; v < volumeCount; ++v)
        {
            float2 span = spans[v];
            if (span.y <= span.x)
            {
                continue;
            }
            if (t >= span.x && t < span.y)
            {
                inside = true;
                stepLength = min(stepLength, max((span.y - span.x) / float(volumeSteps), volumes[v].boundsMax.w));
                next = min(next, span.y);
            }
            else if (span.x > t)
            {
                next = min(next, span.x);
            }
        }
        if (!inside && t >= fogEnd)
        {
            // No medium here: on to where the next one begins.
            t = next;
            continue;
        }
        stepLength = max(min(stepLength, next - t), 1e-5);
        float3 p = origin + rayDir * (t + offset * stepLength);

        float fogExtinction = t < fogEnd ? fog_density(p) : 0.0;
        float extinction = fogExtinction;
        float3 scattering = (float3)(fogExtinction * u_fog.medium.w);
        float3 emission = (float3)(0.0);
        for (int v = 0; v < volumeCount; ++v)
        {
            if (!(t >= spans[v].x && t < spans[v].y))
            {
                continue;
            }
            VolumeRecord record = volumes[v];
            float3 gridPoint;
            float density = volume_density(record, p, gridPoint);
            extinction += density;
            scattering += density * record.albedo.rgb;
            if (record.grids.y != VOLUME_NO_GRID && density > 0.0)
            {
                emission += volume_emission(volume_kelvin(record, gridPoint), record.albedo.w);
            }
        }

        float3 source = emission;
        if (any(scattering > 0.0))
        {
            float sunThrough = sunShadowed ? volume_sun_transmittance(p, towardSun, volumeCount) : 1.0;
            source += scattering * in_scattered_light(p, rayDir, g, sunThrough);
        }
        if (extinction > 1e-6)
        {
            // The light the segment adds and still reaching its start,
            // (scattering * S + emission) / extinction * (1 - exp(-extinction * length)).
            float stepTransmittance = exp(-extinction * stepLength);
            scattered += transmittance * source * ((1.0 - stepTransmittance) / extinction);
            transmittance *= stepTransmittance;
        }
        else
        {
            scattered += transmittance * emission * stepLength;
        }
        t += stepLength;
    }
    return float4(scattered, transmittance);
}

float4 ps_main(fullscreen_varyings input) : SV_Target0
{
    // The full-resolution pixel this texel stands for. The target is
    // ceil(size / 2) wide and high, so texel i covers pixels 2i and 2i + 1
    // and marches from pixel 2i.
    int2 fullSize = texture_size(sceneDepth, 0);
    int2 halfSize = (fullSize + 1) / 2;
    int2 halfPixel = min(((int2)(input.texCoord * ((float2)(halfSize)))), halfSize - 1);
    int2 fullPixel = min(halfPixel * 2, fullSize - 1);
    float depth = sceneDepth.Load(int3(fullPixel, 0)).r;

    // Its world position, unprojected from the pixel's NDC (the sampled
    // depth is its NDC z): the surface under it, or the far plane where
    // nothing was drawn (the scene pass clears depth to 1), which the max
    // distance then caps.
    float2 uv = (((float2)(fullPixel)) + 0.5) / ((float2)(fullSize));
    float4 world = mul(u_frame.inverseViewProjectionMatrix, float4(uv_to_ndc(uv), depth, 1.0));
    float3 target = world.xyz / world.w;

    float3 origin = u_frame.cameraPosition.xyz;
    float3 toTarget = target - origin;
    float sceneDistance = length(toTarget);
    float3 rayDir = toTarget / max(sceneDistance, 0.0001);
    float marchDistance = min(sceneDistance, u_fog.medium.z);

    int steps = clamp(int(u_fog.march.x), 1, FOG_MAX_STEPS);
    float stepLength = marchDistance / float(steps);
    float offset = interleaved_gradient_noise(((float2)(halfPixel)), u_fog.march.y);
    float g = u_fog.medium.y;

    int volumeCount = min(int(u_fog.march.z), VOLUME_MAX_RECORDS);
    if (volumeCount > 0)
    {
        return march_with_volumes(origin, rayDir, sceneDistance, marchDistance, stepLength, offset, g, volumeCount);
    }

    float3 scattered = ((float3)(0.0));
    float transmittance = 1.0;
    for (int i = 0; i < steps; ++i)
    {
        float3 p = origin + rayDir * ((float(i) + offset) * stepLength);
        float extinction = fog_density(p);
        if (extinction <= 0.0)
        {
            continue;
        }
        // With the scattering coefficient equal to the extinction, the
        // light scattered over the segment and still reaching its start is
        // S * (1 - exp(-extinction * stepLength)); the transmittance so far
        // carries it the rest of the way to the camera.
        float stepTransmittance = exp(-extinction * stepLength);
        scattered += transmittance * in_scattered_light(p, rayDir, g, 1.0) * (1.0 - stepTransmittance);
        transmittance *= stepTransmittance;
    }

    return float4(scattered * u_fog.medium.w, transmittance);
}
