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
//     0   float4 medium             x density scale, y anisotropy g,
//                                 z max distance, w intensity
//    16   float4 march              x step count, y noise frame offset
//                                 (z, w unused)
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

// Bounds that keep a pixel's cost fixed however many lights the scene
// has: only the first few point, spot and area lights scatter into the fog.
// Every directional light does (the block holds at most four).
static const int FOG_MAX_POINT_LIGHTS = 4;
static const int FOG_MAX_SPOT_LIGHTS = 4;
static const int FOG_MAX_AREA_LIGHTS = 4;
static const int FOG_MAX_STEPS = 128;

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
// at p, for a ray travelling along rayDir.
float3 in_scattered_light(float3 p, float3 rayDir, float g)
{
    float3 light = u_lights.ambient.rgb;

    for (int i = 0; i < u_lights.counts.x; ++i)
    {
        float3 L = normalize(-u_lights.directional[i].direction.xyz);
        float phase = henyey_greenstein(dot(L, rayDir), g);
        // Through any coloured glass between the light and the point.
        float3 radiance = directional_light_color(i, p) * directional_shadow_transmittance(p, i);
        light += radiance * phase * volume_directional_shadow(p, i);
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
        scattered += transmittance * in_scattered_light(p, rayDir, g) * (1.0 - stepTransmittance);
        transmittance *= stepTransmittance;
    }

    return float4(scattered * u_fog.medium.w, transmittance);
}
