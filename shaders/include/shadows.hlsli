// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// Shadow lookups against the directional shadow map and the local-light
// shadow atlas the scene pass binds in set 0. Every function
// returns 1.0 for fully lit and 0.0 for fully shadowed, and only a light
// with a shadow is ever occluded: every other light returns 1.0.
#ifndef AE_SHADOWS_HLSLI
#define AE_SHADOWS_HLSLI

#include "include/bindings.hlsli"
#include "include/coordinates.hlsli"
#include "include/lights.hlsli"
#include "include/per_frame.hlsli"

// Upper bounds of the directional cascades and of the PCF kernel's taps
// per side, matching rendering_engine::max_shadow_cascades and
// core::shadow_settings::max_pcf_kernel.
#define SHADOW_MAX_CASCADES 4
#define SHADOW_MAX_PCF_TAPS 8

// Directional (cascaded) shadow data, owned by the scene pass alongside
// the lights block. A constant buffer, 320 bytes, matching the scene pass:
//     0   float4x4 lightViewProj[4]  each cascade's light-space view-projection
//   256   float4 splitDepths       view depth at which each cascade ends
//   272   float4 cascadeBias       each cascade's receiver bias, [0, 1] depth
//   288   float4 params            x enabled, y cascade count, z caster light
//                                index, w PCF taps per side
//   304   float4 blend             x cross-fade band before each split, as a
//                                fraction of the cascade's depth range
struct Shadow
{
    float4x4 lightViewProj[SHADOW_MAX_CASCADES];
    float4 splitDepths;
    float4 cascadeBias;
    float4 params;
    float4 blend;
};

[[vk::binding(BINDING_SHADOW, 0)]] ConstantBuffer<Shadow> u_shadow;

// The cascades, one layer each, read through a depth-comparison sampler:
// every lookup compares the reference depth against the four nearest
// texels in hardware and returns the bilinearly weighted lit fraction.
[[vk::binding(BINDING_SHADOW_MAP, 0)]] Texture2DArray shadowMap_texture;
[[vk::binding(BINDING_SHADOW_MAP + BINDING_SAMPLER_OFFSET, 0)]] SamplerComparisonState shadowMap_sampler;

// The local-light shadow atlas, also owned by the scene pass: one depth
// texture whose square tiles each hold one light's view (a spot light's
// perspective map, one of a point light's six cube faces, +X, -X, +Y, -Y,
// +Z, -Z, in consecutive tiles, or one of an area light's five or six, see
// area_shadow), and a storage buffer with an entry
// per tile, which a shadowed local light names its first of in its packed
// entry (LocalLight.position.w, -1 for none). Mirrors
// rendering_engine::gpu_shadow_tile (lighting/packed_lights.hpp):
//     viewProj  the light-space view-projection the tile was rendered with
//     rect      the tile in atlas texture coordinates: xy corner, zw size
//     params    x the receiver depth bias, y the atlas texel size, z the far
//               plane, w the near plane
struct ShadowTile
{
    float4x4 viewProj;
    float4 rect;
    float4 params;
};

[[vk::binding(BINDING_LOCAL_SHADOW_TILES, 0)]] StructuredBuffer<ShadowTile> shadow_tiles;

[[vk::binding(BINDING_LOCAL_SHADOW_ATLAS, 0)]] Texture2D shadowAtlas_texture;
[[vk::binding(BINDING_LOCAL_SHADOW_ATLAS + BINDING_SAMPLER_OFFSET, 0)]] SamplerState shadowAtlas_sampler;

// The first shadow tile of a packed local light, or -1 for none.
int local_shadow_tile(LocalLight light)
{
    return int(light.position.w);
}

// Where worldPosition lands in tile `tile`: the atlas texture coordinate in
// xy and the depth the tile compares against in z, or a depth past 1 for a
// point outside the tile's view (lit).
float3 shadow_tile_coord(ShadowTile tile, float3 worldPosition)
{
    float4 lightClip = mul(tile.viewProj, float4(worldPosition, 1.0));
    float3 proj = lightClip.xyz / lightClip.w;
    // NDC xy in [-1, 1] -> the tile's UV; the depth is already in [0, 1].
    float2 uv = ndc_to_uv(proj.xy);
    if (proj.z > 1.0 || uv.x < 0.0 || uv.x > 1.0 || uv.y < 0.0 || uv.y > 1.0)
    {
        return float3(0.0, 0.0, 2.0);
    }
    return float3(tile.rect.xy + uv * tile.rect.zw, proj.z);
}

// One depth tap of the atlas at uv, kept on the texel centres inside the
// tile so a kernel at the tile's edge repeats its edge texels instead of
// reading a neighbouring tile.
float shadow_atlas_depth(ShadowTile tile, float2 uv)
{
    float half_texel = 0.5 * tile.params.y;
    float2 lo = tile.rect.xy + half_texel;
    float2 hi = tile.rect.xy + tile.rect.zw - half_texel;
    return shadowAtlas_texture.SampleLevel(shadowAtlas_sampler, clamp(uv, lo, hi), 0.0).r;
}

// The shadow term of one cascade for the fragment at worldPosition, with
// slope = 1 - dot(N, L) scaling the cascade's receiver bias. The kernel
// is params.w x params.w hardware-filtered taps one texel apart, so n
// taps span (n + 1) x (n + 1) texels with tent-weighted edges. A point
// outside the cascade's box has no occluder data there and is lit.
float cascade_shadow(int cascade, float3 worldPosition, float slope)
{
    float4 lightClip = mul(u_shadow.lightViewProj[cascade], float4(worldPosition, 1.0));
    float3 proj = lightClip.xyz / lightClip.w;
    // NDC xy in [-1, 1] -> map UV; the depth is already in [0, 1].
    proj.xy = ndc_to_uv(proj.xy);
    if (proj.z > 1.0 || proj.x < 0.0 || proj.x > 1.0 || proj.y < 0.0 || proj.y > 1.0)
    {
        return 1.0;
    }
    float bias = u_shadow.cascadeBias[cascade];
    float reference = proj.z - max(bias * slope, bias * 0.1);
    int taps = clamp(int(u_shadow.params.w), 1, SHADOW_MAX_PCF_TAPS);
    uint width;
    uint height;
    uint layers;
    shadowMap_texture.GetDimensions(width, height, layers);
    float2 texelSize = 1.0 / float2(width, height);
    float start = -0.5 * float(taps - 1);
    float layer = float(cascade);
    float lit = 0.0;
    for (int x = 0; x < taps; ++x)
    {
        for (int y = 0; y < taps; ++y)
        {
            float2 uv = proj.xy + (float2(float(x), float(y)) + start) * texelSize;
            lit += shadowMap_texture.SampleCmpLevelZero(shadowMap_sampler, float3(uv, layer), reference);
        }
    }
    return lit / float(taps * taps);
}

// Directional shadow term for the fragment at worldPosition, lit by
// directional light lightIndex along L with shading normal N. The
// cascade is the first whose split lies at or beyond the fragment's view
// depth (past the last split the last cascade still covers what its box
// holds). Across a band before each split the term cross-fades into the
// next cascade, whose box the shadow pass fits to cover the band, so the
// change in texel density never shows as a seam.
float directional_shadow(float3 worldPosition, int lightIndex, float3 N, float3 L)
{
    if (u_shadow.params.x == 0.0 || lightIndex != int(u_shadow.params.z))
    {
        return 1.0;
    }
    int count = clamp(int(u_shadow.params.y), 1, SHADOW_MAX_CASCADES);
    float viewDepth = -mul(u_frame.viewMatrix, float4(worldPosition, 1.0)).z;
    int cascade = count - 1;
    for (int i = 0; i < count - 1; ++i)
    {
        if (viewDepth <= u_shadow.splitDepths[i])
        {
            cascade = i;
            break;
        }
    }

    float slope = 1.0 - dot(N, L);
    float shadow = cascade_shadow(cascade, worldPosition, slope);
    if (cascade < count - 1)
    {
        float end = u_shadow.splitDepths[cascade];
        float begin = cascade > 0 ? u_shadow.splitDepths[cascade - 1] : 0.0;
        float band = u_shadow.blend.x * (end - begin);
        float fade = band > 0.0 ? (end - viewDepth) / band : 1.0;
        if (fade < 1.0)
        {
            float next = cascade_shadow(cascade + 1, worldPosition, slope);
            shadow = lerp(next, shadow, clamp(fade, 0.0, 1.0));
        }
    }
    return shadow;
}

// The cube face of a point light that holds direction d from the light:
// the face of d's major axis, in the order +X, -X, +Y, -Y, +Z, -Z.
int point_shadow_face(float3 d)
{
    float3 a = abs(d);
    if (a.x >= a.y && a.x >= a.z)
    {
        return d.x >= 0.0 ? 0 : 1;
    }
    if (a.y >= a.z)
    {
        return d.y >= 0.0 ? 2 : 3;
    }
    return d.z >= 0.0 ? 4 : 5;
}

// Point shadow term for the fragment at worldPosition, lit by point light
// lightIndex along L with shading normal N: the tile of the cube face the
// fragment lies in, if the light has tiles, with a 3x3 PCF kernel one tile
// texel apart. Each face is rendered a little wider than its 90 degrees,
// so the kernel at a face's edge still reads depth the face's view holds.
float point_shadow(float3 worldPosition, int lightIndex, float3 N, float3 L)
{
    LocalLight light = point_light(lightIndex);
    int firstTile = local_shadow_tile(light);
    if (firstTile < 0)
    {
        return 1.0;
    }
    float3 toFrag = worldPosition - light.position.xyz;
    ShadowTile tile = shadow_tiles[firstTile + point_shadow_face(toFrag)];
    // Past the far plane no face holds the receiver: unshadowed.
    float3 a = abs(toFrag);
    if (max(a.x, max(a.y, a.z)) >= tile.params.z)
    {
        return 1.0;
    }
    float3 coord = shadow_tile_coord(tile, worldPosition);
    if (coord.z > 1.0)
    {
        return 1.0;
    }
    float bias = max(tile.params.x * (1.0 - dot(N, L)), tile.params.x * 0.1);
    float texel = tile.params.y;
    float lit = 0.0;
    for (int x = -1; x <= 1; ++x)
    {
        for (int y = -1; y <= 1; ++y)
        {
            float closest = shadow_atlas_depth(tile, coord.xy + float2(x, y) * texel);
            lit += (coord.z - bias > closest) ? 0.0 : 1.0;
        }
    }
    return lit / 9.0;
}

// Spot shadow term for the fragment at worldPosition, lit by spot light
// lightIndex along L with shading normal N: the light's tile of the atlas,
// if it has one, through its perspective projection, with a 5x5 PCF kernel
// one tile texel apart.
float spot_shadow(float3 worldPosition, int lightIndex, float3 N, float3 L)
{
    int tileIndex = local_shadow_tile(spot_light(lightIndex));
    if (tileIndex < 0)
    {
        return 1.0;
    }
    ShadowTile tile = shadow_tiles[tileIndex];
    float3 coord = shadow_tile_coord(tile, worldPosition);
    if (coord.z > 1.0)
    {
        return 1.0;
    }
    float bias = max(tile.params.x * (1.0 - dot(N, L)), tile.params.x * 0.1);
    float texel = tile.params.y;
    float lit = 0.0;
    for (int x = -2; x <= 2; ++x)
    {
        for (int y = -2; y <= 2; ++y)
        {
            float closest = shadow_atlas_depth(tile, coord.xy + float2(x, y) * texel);
            lit += (coord.z - bias > closest) ? 0.0 : 1.0;
        }
    }
    return lit / 25.0;
}

// The largest radius, in a tile's texels, an area light's penumbra filter
// reaches: a light far larger than the distance to its occluders blurs no
// further.
#define AE_AREA_SHADOW_MAX_RADIUS 24.0

// The linear depth from the light of a depth the tile stores, through the
// tile's near (params.w) and far (params.z) planes.
float shadow_tile_linear_depth(ShadowTile tile, float depth)
{
    float n = tile.params.w;
    float f = tile.params.z;
    return n * f / max(f - depth * (f - n), 1e-6);
}

// Area shadow term for the fragment at worldPosition, lit by area light
// areaIndex along L (toward its centre) with shading normal N: the tile of
// the cube face the fragment lies in, if the light has tiles. A tube's
// faces are a point light's, on the world axes; a rect's or a disc's are
// in its own frame (its forward axis, its first axis and their cross
// product), without the face behind a one-sided one, which lights nothing
// there. With a penumbra size (LocalLight.attenuation.y, see
// rendering_engine::local_shadow_light) a search of the occluders around
// the fragment's texel finds their mean depth, and the PCF kernel widens to
// the penumbra the light's size casts over the distance from them to the
// receiver (Fernando, "Percentage-Closer Soft Shadows", 2005), measured on
// the face, which spans 90 degrees; without one, a point light's fixed 3x3
// kernel.
float area_shadow(float3 worldPosition, int areaIndex, float3 N, float3 L)
{
    LocalLight light = area_light(areaIndex);
    int firstTile = local_shadow_tile(light);
    if (firstTile < 0)
    {
        return 1.0;
    }
    float3 toFrag = worldPosition - light.position.xyz;
    float3 local = toFrag;
    if (light.cone.w < 1.5)
    {
        float3 tangent = normalize(light.direction.xyz);
        float3 forward = normalize(cross(light.direction.xyz, light.cone.xyz));
        float3 up = cross(forward, tangent);
        local = float3(dot(toFrag, forward), dot(toFrag, tangent), dot(toFrag, up));
    }
    int face = point_shadow_face(local);
    if (light.cone.w < 1.5 && light.direction.w < 0.5)
    {
        if (face == 1)
        {
            return 1.0;
        }
        face = face == 0 ? 0 : face - 1;
    }
    ShadowTile tile = shadow_tiles[firstTile + face];
    float3 a = abs(local);
    float receiver = max(a.x, max(a.y, a.z));
    if (receiver >= tile.params.z)
    {
        return 1.0;
    }
    float3 coord = shadow_tile_coord(tile, worldPosition);
    if (coord.z > 1.0)
    {
        return 1.0;
    }
    float bias = max(tile.params.x * (1.0 - dot(N, L)), tile.params.x * 0.1);
    float reference = coord.z - bias;
    float texel = tile.params.y;
    float size = light.attenuation.y;
    if (size <= 0.0)
    {
        float fixedLit = 0.0;
        for (int x = -1; x <= 1; ++x)
        {
            for (int y = -1; y <= 1; ++y)
            {
                float closest = shadow_atlas_depth(tile, coord.xy + float2(x, y) * texel);
                fixedLit += (reference > closest) ? 0.0 : 1.0;
            }
        }
        return fixedLit / 9.0;
    }

    // A face spans 2 * receiver world units at the receiver's depth, over
    // its tile's width in atlas units.
    float worldToAtlas = tile.rect.z / (2.0 * receiver);
    float maxRadius = AE_AREA_SHADOW_MAX_RADIUS * texel;
    // The occluders: within the light's size around the texel, as seen
    // from the receiver, their mean linear depth.
    float searchRadius = clamp(0.5 * size * worldToAtlas, texel, maxRadius);
    float blockerSum = 0.0;
    float blockers = 0.0;
    [unroll] for (int bx = 0; bx < 4; ++bx)
    {
        [unroll] for (int by = 0; by < 4; ++by)
        {
            float2 offset = (float2(bx, by) - 1.5) / 1.5 * searchRadius;
            float closest = shadow_atlas_depth(tile, coord.xy + offset);
            if (reference > closest)
            {
                blockerSum += shadow_tile_linear_depth(tile, closest);
                blockers += 1.0;
            }
        }
    }
    if (blockers == 0.0)
    {
        return 1.0;
    }
    float blocker = blockerSum / blockers;
    float penumbra = size * max(receiver - blocker, 0.0) / max(blocker, 1e-4);
    float radius = clamp(0.5 * penumbra * worldToAtlas, texel, maxRadius);
    float lit = 0.0;
    [unroll] for (int px = -2; px <= 2; ++px)
    {
        [unroll] for (int py = -2; py <= 2; ++py)
        {
            float closest = shadow_atlas_depth(tile, coord.xy + float2(px, py) * (0.5 * radius));
            lit += (reference > closest) ? 0.0 : 1.0;
        }
    }
    return lit / 25.0;
}

#endif // AE_SHADOWS_HLSLI
