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
//                                fraction of the cascade's depth range, y 1
//                                while the transmittance map holds coloured
//                                casters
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

// The cascades' transmittance map (passes/translucent_shadow.hpp), a layer
// per cascade at a texel per two of the cascade's a side: the light the
// coloured translucent casters let through in rgb, the nearest one's
// light-space depth in a. Read texel by texel, through no sampler.
[[vk::binding(BINDING_SHADOW_TRANSMITTANCE, 0)]] Texture2DArray shadowTransmittance;

// The directional virtual shadow map (rendering_engine::virtual_shadow_map,
// passes/virtual_shadow_map.hpp), which replaces the cascades while the
// virtual shadow pass runs: its pages are square slots of the texture at
// shadowMap (layer 0), and this buffer holds the clipmap and each level's
// page table, written by pack_virtual_shadow_buffer, in rows of four words:
//     0   x active, y level count, z caster light index, w PCF taps per side
//     1   asfloat: x level 0's page edge, y depth range, z receiver bias in
//         texels, w the pool's edge in texels
//     2   asfloat xyz the camera the levels are picked from; w (uint) the
//         pool's slots a side
//     3-5 asfloat: the rows of the world -> (clipmap x, clipmap y, depth)
//         transform
//     6   asfloat: x what a screen pixel spans of a unit distance from the
//         camera, y a local light face's receiver bias
//     7+  per level: xy (int) the clipmap page of the window's first page
// then, from row AE_VSM_TABLE_ROW, per level a word per window page (four a
// row, by y * AE_VSM_LEVEL_PAGES + x): its slot plus one, 0 for no depth;
// then, from row AE_VSM_SUN_ROWS, AE_VSM_FACE_ROWS rows per local light face
// (virtual_face_shadow).
#define AE_VSM_PAGE_TEXELS 128
#define AE_VSM_LEVEL_PAGES 16
#define AE_VSM_MAX_LEVELS 16
#define AE_VSM_TABLE_ROW (7 + AE_VSM_MAX_LEVELS)
#define AE_VSM_SUN_ROWS (AE_VSM_TABLE_ROW + AE_VSM_MAX_LEVELS * AE_VSM_LEVEL_PAGES * AE_VSM_LEVEL_PAGES / 4)
// A face: four rows of its view-projection, a row of its mip-0 texel angle,
// near and far planes and in-use flag, then a word per page of its five
// mips, 16 x 16 pages at mip 0 down to one.
#define AE_VSM_FACE_MIPS 5
#define AE_VSM_FACE_PAGES 341
#define AE_VSM_FACE_ROWS (5 + (AE_VSM_FACE_PAGES + 3) / 4)
// Pages a level's window reaches past the camera, at least, for the
// distance it covers (virtual_shadow_coverage_pages).
#define AE_VSM_COVERAGE_PAGES 6.5

[[vk::binding(BINDING_VIRTUAL_SHADOW, 0)]] StructuredBuffer<uint4> virtual_shadow;

bool virtual_shadow_active()
{
    return virtual_shadow[0].x != 0u;
}

// The page table entry of window page `page` of `level`: its slot plus one.
uint virtual_shadow_entry(int level, int page)
{
    uint index = uint(level) * (AE_VSM_LEVEL_PAGES * AE_VSM_LEVEL_PAGES) + uint(page);
    uint4 row = virtual_shadow[AE_VSM_TABLE_ROW + index / 4u];
    uint lane = index % 4u;
    return lane == 0u ? row.x : lane == 1u ? row.y : lane == 2u ? row.z : row.w;
}

// The world point's clipmap coordinates in xy and its depth in z.
float3 virtual_shadow_coordinates(float3 worldPosition)
{
    float4 p = float4(worldPosition, 1.0);
    return float3(dot(asfloat(virtual_shadow[3]), p), dot(asfloat(virtual_shadow[4]), p),
                  dot(asfloat(virtual_shadow[5]), p));
}

// The slot (plus one) holding the page of `level` at virtual texel `texel`
// of that level, or 0 for none or outside the level's window.
uint virtual_shadow_page_slot(int level, float2 texel)
{
    int2 page = int2(floor(texel / float(AE_VSM_PAGE_TEXELS))) - asint(virtual_shadow[7 + level].xy);
    if (any(page < 0) || any(page >= AE_VSM_LEVEL_PAGES))
    {
        return 0u;
    }
    return virtual_shadow_entry(level, page.y * AE_VSM_LEVEL_PAGES + page.x);
}

// The pool texture coordinate of virtual texel `texel` read from slot
// `slot` (plus one), kept on the texel centres inside the slot's page.
float2 virtual_shadow_pool_uv(uint slot, float2 texel)
{
    uint slotsASide = virtual_shadow[2].w;
    float poolSize = asfloat(virtual_shadow[1].w);
    uint index = slot - 1u;
    float2 corner = float2(float(index % slotsASide), float(index / slotsASide)) * float(AE_VSM_PAGE_TEXELS);
    float2 inPage = texel - floor(texel / float(AE_VSM_PAGE_TEXELS)) * float(AE_VSM_PAGE_TEXELS);
    inPage = clamp(inPage, 0.5, float(AE_VSM_PAGE_TEXELS) - 0.5);
    return (corner + inPage) / poolSize;
}

// The finest level that holds the receiver at worldPosition: the first
// whose reach covers its distance from the camera and whose page holds
// depth there, falling back to the coarser ones; -1 for none. `coord` is
// the receiver's virtual_shadow_coordinates.
int virtual_shadow_level(float3 worldPosition, float3 coord)
{
    int count = int(virtual_shadow[0].y);
    float firstPage = asfloat(virtual_shadow[1].x);
    float distanceToCamera = length(worldPosition - asfloat(virtual_shadow[2].xyz));
    float reach = AE_VSM_COVERAGE_PAGES * firstPage;
    int level = distanceToCamera > reach ? int(ceil(log2(distanceToCamera / reach))) : 0;
    for (; level < count; ++level)
    {
        float texelSize = firstPage * exp2(float(level)) / float(AE_VSM_PAGE_TEXELS);
        if (virtual_shadow_page_slot(level, coord.xy / texelSize) != 0u)
        {
            return level;
        }
    }
    return -1;
}

// The virtual shadow term of the fragment at worldPosition, with slope =
// 1 - dot(N, L) scaling the receiver bias, through `taps` x `taps`
// hardware-filtered taps one texel apart of the level that holds it. A tap
// whose page holds no depth reads the fragment's own page instead.
float virtual_shadow_filtered(float3 worldPosition, float slope, int taps)
{
    float3 coord = virtual_shadow_coordinates(worldPosition);
    int level = virtual_shadow_level(worldPosition, coord);
    if (level < 0 || coord.z > 1.0)
    {
        return 1.0;
    }
    float firstPage = asfloat(virtual_shadow[1].x);
    float texelSize = firstPage * exp2(float(level)) / float(AE_VSM_PAGE_TEXELS);
    float2 texel = coord.xy / texelSize;
    uint centreSlot = virtual_shadow_page_slot(level, texel);
    float2 centrePage = floor(texel / float(AE_VSM_PAGE_TEXELS)) * float(AE_VSM_PAGE_TEXELS);
    float bias = asfloat(virtual_shadow[1].z) * texelSize / asfloat(virtual_shadow[1].y);
    float reference = coord.z - max(bias * slope, bias * 0.1);
    float start = -0.5 * float(taps - 1);
    float lit = 0.0;
    for (int x = 0; x < taps; ++x)
    {
        for (int y = 0; y < taps; ++y)
        {
            float2 tapTexel = texel + float2(float(x), float(y)) + start;
            uint slot = virtual_shadow_page_slot(level, tapTexel);
            if (slot == 0u)
            {
                slot = centreSlot;
                tapTexel = clamp(tapTexel, centrePage, centrePage + float(AE_VSM_PAGE_TEXELS) - 0.5);
            }
            float2 uv = virtual_shadow_pool_uv(slot, tapTexel);
            lit += shadowMap_texture.SampleCmpLevelZero(shadowMap_sampler, float3(uv, 0.0), reference);
        }
    }
    return lit / float(taps * taps);
}

// Word `index` of the buffer, four to a row.
uint virtual_shadow_word(uint index)
{
    uint4 row = virtual_shadow[index / 4u];
    uint lane = index % 4u;
    return lane == 0u ? row.x : lane == 1u ? row.y : lane == 2u ? row.z : row.w;
}

// The first page of mip `mip` among a face's pages.
uint virtual_face_mip_offset(uint mip)
{
    uint offset = 0u;
    for (uint m = 0u; m < mip; ++m)
    {
        uint pages = uint(AE_VSM_LEVEL_PAGES) >> m;
        offset += pages * pages;
    }
    return offset;
}

// The slot (plus one) holding the page of mip `mip` of the face whose rows
// start at `base`, at its texel `texel` of that mip, or 0 for none.
uint virtual_face_page_slot(uint base, uint mip, float2 texel)
{
    uint pages = uint(AE_VSM_LEVEL_PAGES) >> mip;
    int2 page = int2(floor(texel / float(AE_VSM_PAGE_TEXELS)));
    if (any(page < 0) || any(page >= int(pages)))
    {
        return 0u;
    }
    uint index = virtual_face_mip_offset(mip) + uint(page.y) * pages + uint(page.x);
    return virtual_shadow_word((base + 5u) * 4u + index);
}

// The shadow term of local light face `face` of the virtual shadow map for
// the fragment at worldPosition, with slope = 1 - dot(N, L) scaling the
// receiver bias: the mip whose texels there span about a screen pixel, or
// the first coarser one whose page holds depth, filtered over
// (2 radius + 1)^2 hardware-compared taps one texel apart. A tap whose page
// holds no depth reads the fragment's own page instead, and a fragment
// outside the face's view is lit.
float virtual_face_shadow(int face, float3 worldPosition, float slope, int radius)
{
    uint base = uint(AE_VSM_SUN_ROWS) + uint(face) * uint(AE_VSM_FACE_ROWS);
    uint4 info = virtual_shadow[base + 4u];
    if (info.w == 0u)
    {
        return 1.0;
    }
    float4 p = float4(worldPosition, 1.0);
    float4 clip = float4(dot(asfloat(virtual_shadow[base]), p), dot(asfloat(virtual_shadow[base + 1u]), p),
                         dot(asfloat(virtual_shadow[base + 2u]), p), dot(asfloat(virtual_shadow[base + 3u]), p));
    if (clip.w <= 0.0)
    {
        return 1.0;
    }
    float3 ndc = clip.xyz / clip.w;
    if (ndc.z > 1.0 || abs(ndc.x) > 1.0 || abs(ndc.y) > 1.0)
    {
        return 1.0;
    }
    float2 uv = ndc_to_uv(ndc.xy);

    float texelSize = clip.w * asfloat(info.x);
    float pixel = length(worldPosition - asfloat(virtual_shadow[2].xyz)) * asfloat(virtual_shadow[6].x);
    uint mip = pixel > texelSize ? uint(min(floor(log2(pixel / texelSize)), float(AE_VSM_FACE_MIPS - 1))) : 0u;
    for (; mip < uint(AE_VSM_FACE_MIPS); ++mip)
    {
        float resolution = float(uint(AE_VSM_LEVEL_PAGES * AE_VSM_PAGE_TEXELS) >> mip);
        if (virtual_face_page_slot(base, mip, uv * resolution) != 0u)
        {
            break;
        }
    }
    if (mip >= uint(AE_VSM_FACE_MIPS))
    {
        return 1.0;
    }

    float resolution = float(uint(AE_VSM_LEVEL_PAGES * AE_VSM_PAGE_TEXELS) >> mip);
    float2 texel = uv * resolution;
    uint centreSlot = virtual_face_page_slot(base, mip, texel);
    float2 centrePage = floor(texel / float(AE_VSM_PAGE_TEXELS)) * float(AE_VSM_PAGE_TEXELS);
    float bias = asfloat(virtual_shadow[6].y);
    float reference = ndc.z - max(bias * slope, bias * 0.1);
    float lit = 0.0;
    for (int x = -radius; x <= radius; ++x)
    {
        for (int y = -radius; y <= radius; ++y)
        {
            float2 tapTexel = clamp(texel + float2(float(x), float(y)), 0.5, resolution - 0.5);
            uint slot = virtual_face_page_slot(base, mip, tapTexel);
            if (slot == 0u)
            {
                slot = centreSlot;
                tapTexel = clamp(tapTexel, centrePage, centrePage + float(AE_VSM_PAGE_TEXELS) - 0.5);
            }
            float2 poolUv = virtual_shadow_pool_uv(slot, tapTexel);
            lit += shadowMap_texture.SampleCmpLevelZero(shadowMap_sampler, float3(poolUv, 0.0), reference);
        }
    }
    float side = float(2 * radius + 1);
    return lit / (side * side);
}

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

// The first shadow tile of a packed local light, -1 for none, or -2 - its
// first face of the virtual shadow map (virtual_face_shadow).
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

// The cascade the fragment at worldPosition, viewDepth in front of the
// camera, takes its directional shadow from: the first whose split lies at
// or beyond its view depth (past the last split the last cascade still
// covers what its box holds).
int shadow_cascade(float viewDepth)
{
    int count = clamp(int(u_shadow.params.y), 1, SHADOW_MAX_CASCADES);
    for (int i = 0; i < count - 1; ++i)
    {
        if (viewDepth <= u_shadow.splitDepths[i])
        {
            return i;
        }
    }
    return count - 1;
}

// Directional shadow term for the fragment at worldPosition, lit by
// directional light lightIndex along L with shading normal N: the virtual
// shadow map's while it is active (virtual_shadow_filtered), otherwise the
// cascades'. The cascade is the first whose split lies at or beyond the
// fragment's view depth (past the last split the last cascade still covers what its box
// holds). Across a band before each split the term cross-fades into the
// next cascade, whose box the shadow pass fits to cover the band, so the
// change in texel density never shows as a seam.
float directional_shadow(float3 worldPosition, int lightIndex, float3 N, float3 L)
{
    if (virtual_shadow_active())
    {
        if (lightIndex != int(virtual_shadow[0].z))
        {
            return 1.0;
        }
        int taps = clamp(int(virtual_shadow[0].w), 1, SHADOW_MAX_PCF_TAPS);
        return virtual_shadow_filtered(worldPosition, 1.0 - dot(N, L), taps);
    }
    if (u_shadow.params.x == 0.0 || lightIndex != int(u_shadow.params.z))
    {
        return 1.0;
    }
    int count = clamp(int(u_shadow.params.y), 1, SHADOW_MAX_CASCADES);
    float viewDepth = -mul(u_frame.viewMatrix, float4(worldPosition, 1.0)).z;
    int cascade = shadow_cascade(viewDepth);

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

// The light of directional light lightIndex the coloured translucent
// casters between it and the fragment at worldPosition let through, per
// channel (rendering_engine::translucent_shadow_tint): the transmittance
// map of the fragment's cascade where the fragment lies past the nearest
// caster there by more than the cascade's receiver bias, bilinearly
// weighted over the four nearest texels, and all of it elsewhere, for any
// other light, while the virtual shadow map stands in for the cascades
// (it casts them dithered) and while no coloured caster was drawn.
float3 directional_shadow_transmittance(float3 worldPosition, int lightIndex)
{
    if (virtual_shadow_active() || u_shadow.params.x == 0.0 || u_shadow.blend.y == 0.0 ||
        lightIndex != int(u_shadow.params.z))
    {
        return (float3)(1.0);
    }
    float viewDepth = -mul(u_frame.viewMatrix, float4(worldPosition, 1.0)).z;
    int cascade = shadow_cascade(viewDepth);
    float4 lightClip = mul(u_shadow.lightViewProj[cascade], float4(worldPosition, 1.0));
    float3 proj = lightClip.xyz / lightClip.w;
    proj.xy = ndc_to_uv(proj.xy);
    if (proj.z > 1.0 || proj.x < 0.0 || proj.x > 1.0 || proj.y < 0.0 || proj.y > 1.0)
    {
        return (float3)(1.0);
    }
    float reference = proj.z - max(u_shadow.cascadeBias[cascade], 1e-3);
    uint width;
    uint height;
    uint layers;
    shadowTransmittance.GetDimensions(width, height, layers);
    float2 texel = proj.xy * float2(width, height) - 0.5;
    float2 base = floor(texel);
    float2 weight = texel - base;
    int2 last = int2(width, height) - 1;
    float3 light = (float3)(0.0);
    for (int y = 0; y < 2; ++y)
    {
        for (int x = 0; x < 2; ++x)
        {
            int2 coord = clamp(int2(base) + int2(x, y), int2(0, 0), last);
            float4 stored = shadowTransmittance.Load(int4(coord, cascade, 0));
            float3 through = reference > stored.a ? stored.rgb : (float3)(1.0);
            float share = (x == 0 ? 1.0 - weight.x : weight.x) * (y == 0 ? 1.0 - weight.y : weight.y);
            light += through * share;
        }
    }
    return light;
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
// lightIndex along L with shading normal N: the virtual shadow map's face
// the fragment lies in, if the light has faces, or the tile of that cube
// face, if the light has tiles, with a 3x3 PCF kernel one tile
// texel apart. Each face is rendered a little wider than its 90 degrees,
// so the kernel at a face's edge still reads depth the face's view holds.
float point_shadow(float3 worldPosition, int lightIndex, float3 N, float3 L)
{
    LocalLight light = point_light(lightIndex);
    int firstTile = local_shadow_tile(light);
    float3 toFrag = worldPosition - light.position.xyz;
    if (firstTile < -1)
    {
        return virtual_face_shadow(-2 - firstTile + point_shadow_face(toFrag), worldPosition, 1.0 - dot(N, L), 1);
    }
    if (firstTile < 0)
    {
        return 1.0;
    }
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
// lightIndex along L with shading normal N: the light's face of the virtual
// shadow map, if it has one, or its tile of the atlas, if it has one, through its perspective projection, with a 5x5 PCF kernel
// one tile texel apart.
float spot_shadow(float3 worldPosition, int lightIndex, float3 N, float3 L)
{
    int tileIndex = local_shadow_tile(spot_light(lightIndex));
    if (tileIndex < -1)
    {
        return virtual_face_shadow(-2 - tileIndex, worldPosition, 1.0 - dot(N, L), 2);
    }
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
