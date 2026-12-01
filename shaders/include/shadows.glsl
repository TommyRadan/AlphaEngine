// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// Shadow lookups against the directional and omni shadow maps and the
// local-light shadow atlas the scene pass binds in set 0. Every function
// returns 1.0 for fully lit and 0.0 for fully shadowed, and only a light
// with a shadow is ever occluded: every other light returns 1.0.
#ifndef AE_SHADOWS_GLSL
#define AE_SHADOWS_GLSL

#include "include/bindings.glsl"
#include "include/coordinates.glsl"
#include "include/lights.glsl"
#include "include/per_frame.glsl"

// Upper bounds of the directional cascades and of the PCF kernel's taps
// per side, matching rendering_engine::max_shadow_cascades and
// core::shadow_settings::max_pcf_kernel.
#define SHADOW_MAX_CASCADES 4
#define SHADOW_MAX_PCF_TAPS 8

// Directional (cascaded) shadow data, owned by the scene pass alongside
// the lights block. std140, 320 bytes, matching the scene pass:
//     0   mat4 lightViewProj[4]  each cascade's light-space view-projection
//   256   vec4 splitDepths       view depth at which each cascade ends
//   272   vec4 cascadeBias       each cascade's receiver bias, [0, 1] depth
//   288   vec4 params            x enabled, y cascade count, z caster light
//                                index, w PCF taps per side
//   304   vec4 blend             x cross-fade band before each split, as a
//                                fraction of the cascade's depth range
layout(set = 0, binding = BINDING_SHADOW, std140) uniform Shadow
{
    mat4 lightViewProj[SHADOW_MAX_CASCADES];
    vec4 splitDepths;
    vec4 cascadeBias;
    vec4 params;
    vec4 blend;
} u_shadow;

// The cascades, one layer each, read through a depth-comparison sampler:
// every lookup compares the reference depth against the four nearest
// texels in hardware and returns the bilinearly weighted lit fraction.
layout(set = 0, binding = BINDING_SHADOW_MAP) uniform texture2DArray shadowMap_texture;
layout(set = 0, binding = BINDING_SHADOW_MAP + BINDING_SAMPLER_OFFSET) uniform samplerShadow shadowMap_sampler;
#define shadowMap sampler2DArrayShadow(shadowMap_texture, shadowMap_sampler)

// Omni (point-light) shadow data, also owned by the scene pass: the six
// face view-projections the point shadow pass rendered with, the
// caster's world position (w = the faces' near plane) and params:
// x enabled, y bias, z caster point-light index, w the faces' far plane.
// The depth cube map follows: one face per +-X / +-Y / +-Z, each a
// 90-degree perspective from the light, so a lookup direction selects
// the face the hardware way and the receiver's depth in that face is
// reconstructed from the near / far planes (point_face_depth) rather
// than through the matrix.
layout(set = 0, binding = BINDING_POINT_SHADOW, std140) uniform PointShadow
{
    mat4 faceViewProj[6];
    vec4 lightPos;
    vec4 params;
} u_point_shadow;

layout(set = 0, binding = BINDING_POINT_SHADOW_MAP) uniform textureCube pointShadowMap_texture;
layout(set = 0, binding = BINDING_POINT_SHADOW_MAP + BINDING_SAMPLER_OFFSET) uniform sampler pointShadowMap_sampler;
#define pointShadowMap samplerCube(pointShadowMap_texture, pointShadowMap_sampler)

// The local-light shadow atlas, also owned by the scene pass: one depth
// texture whose square tiles each hold one light's view (a spot light's
// perspective map), and a storage buffer with an entry per tile, which a
// shadowed local light names its first of in its packed entry
// (LocalLight.position.w, -1 for none). Mirrors
// rendering_engine::gpu_shadow_tile (lighting/packed_lights.hpp):
//     viewProj  the light-space view-projection the tile was rendered with
//     rect      the tile in atlas texture coordinates: xy corner, zw size
//     params    x the receiver depth bias, y the atlas texel size
struct ShadowTile
{
    mat4 viewProj;
    vec4 rect;
    vec4 params;
};

layout(set = 0, binding = BINDING_LOCAL_SHADOW_TILES, std430) readonly buffer ShadowTiles
{
    ShadowTile shadow_tiles[];
};

layout(set = 0, binding = BINDING_LOCAL_SHADOW_ATLAS) uniform texture2D shadowAtlas_texture;
layout(set = 0, binding = BINDING_LOCAL_SHADOW_ATLAS + BINDING_SAMPLER_OFFSET) uniform sampler shadowAtlas_sampler;
#define shadowAtlas sampler2D(shadowAtlas_texture, shadowAtlas_sampler)

// The first shadow tile of a packed local light, or -1 for none.
int local_shadow_tile(LocalLight light)
{
    return int(light.position.w);
}

// Where worldPosition lands in tile `tile`: the atlas texture coordinate in
// xy and the depth the tile compares against in z, or a depth past 1 for a
// point outside the tile's view (lit).
vec3 shadow_tile_coord(ShadowTile tile, vec3 worldPosition)
{
    vec4 lightClip = tile.viewProj * vec4(worldPosition, 1.0);
    vec3 proj = lightClip.xyz / lightClip.w;
    // NDC xy in [-1, 1] -> the tile's UV; the depth is already in [0, 1].
    vec2 uv = ndc_to_uv(proj.xy);
    if (proj.z > 1.0 || uv.x < 0.0 || uv.x > 1.0 || uv.y < 0.0 || uv.y > 1.0)
    {
        return vec3(0.0, 0.0, 2.0);
    }
    return vec3(tile.rect.xy + uv * tile.rect.zw, proj.z);
}

// One depth tap of the atlas at uv, kept on the texel centres inside the
// tile so a kernel at the tile's edge repeats its edge texels instead of
// reading a neighbouring tile.
float shadow_atlas_depth(ShadowTile tile, vec2 uv)
{
    float half_texel = 0.5 * tile.params.y;
    vec2 lo = tile.rect.xy + half_texel;
    vec2 hi = tile.rect.xy + tile.rect.zw - half_texel;
    return texture(shadowAtlas, clamp(uv, lo, hi)).r;
}

// The shadow term of one cascade for the fragment at worldPosition, with
// slope = 1 - dot(N, L) scaling the cascade's receiver bias. The kernel
// is params.w x params.w hardware-filtered taps one texel apart, so n
// taps span (n + 1) x (n + 1) texels with tent-weighted edges. A point
// outside the cascade's box has no occluder data there and is lit.
float cascade_shadow(int cascade, vec3 worldPosition, float slope)
{
    vec4 lightClip = u_shadow.lightViewProj[cascade] * vec4(worldPosition, 1.0);
    vec3 proj = lightClip.xyz / lightClip.w;
    // NDC xy in [-1, 1] -> map UV; the depth is already in [0, 1].
    proj.xy = ndc_to_uv(proj.xy);
    if (proj.z > 1.0 || proj.x < 0.0 || proj.x > 1.0 || proj.y < 0.0 || proj.y > 1.0)
    {
        return 1.0;
    }
    float bias = u_shadow.cascadeBias[cascade];
    float reference = proj.z - max(bias * slope, bias * 0.1);
    int taps = clamp(int(u_shadow.params.w), 1, SHADOW_MAX_PCF_TAPS);
    vec2 texelSize = 1.0 / vec2(textureSize(shadowMap, 0).xy);
    float start = -0.5 * float(taps - 1);
    float layer = float(cascade);
    float lit = 0.0;
    for (int x = 0; x < taps; ++x)
    {
        for (int y = 0; y < taps; ++y)
        {
            vec2 uv = proj.xy + (vec2(float(x), float(y)) + start) * texelSize;
            lit += texture(shadowMap, vec4(uv, layer, reference));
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
float directional_shadow(vec3 worldPosition, int lightIndex, vec3 N, vec3 L)
{
    if (u_shadow.params.x == 0.0 || lightIndex != int(u_shadow.params.z))
    {
        return 1.0;
    }
    int count = clamp(int(u_shadow.params.y), 1, SHADOW_MAX_CASCADES);
    float viewDepth = -(u_frame.viewMatrix * vec4(worldPosition, 1.0)).z;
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
            shadow = mix(next, shadow, clamp(fade, 0.0, 1.0));
        }
    }
    return shadow;
}

// The window-space depth a face of the omni cube stores for a point at
// distance z along that face's axis: the 90-degree perspective with the
// pass's near / far planes, whose [0, 1] NDC depth the rasteriser stores
// unchanged (see depth_utils.glsl). Every face has the same near and
// far, so the depth depends only on the distance along the face axis,
// never on which face or where within it.
float point_face_depth(float z)
{
    float n = u_point_shadow.lightPos.w;
    float f = u_point_shadow.params.w;
    return f / (f - n) - (f * n) / ((f - n) * max(z, n));
}

// The receiver's depth in the face a lookup direction lands on. The
// cube map picks the face by the major axis of the direction, so the
// receiver's coordinate along that axis is what the face compared
// against; a kernel tap that crosses a face edge is then compared in
// the neighbour's terms rather than mismatched.
float point_receiver_depth(vec3 toFrag, vec3 dir)
{
    vec3 a = abs(dir);
    float z;
    if (a.x >= a.y && a.x >= a.z)
    {
        z = abs(toFrag.x);
    }
    else if (a.y >= a.z)
    {
        z = abs(toFrag.y);
    }
    else
    {
        z = abs(toFrag.z);
    }
    return point_face_depth(z);
}

// Omni shadow term for the fragment at worldPosition, lit by point light
// lightIndex along L with shading normal N. Samples the depth cube along
// (fragment - light) with a 3x3 PCF kernel stepped one face texel at a
// time across the face the fragment lands on, and compares each tap
// against the receiver depth reconstructed for the face the tap hits.
float point_shadow(vec3 worldPosition, int lightIndex, vec3 N, vec3 L)
{
    if (u_point_shadow.params.x == 0.0 || lightIndex != int(u_point_shadow.params.z))
    {
        return 1.0;
    }
    vec3 toFrag = worldPosition - u_point_shadow.lightPos.xyz;
    vec3 a = abs(toFrag);
    float major = max(a.x, max(a.y, a.z));
    // Past the far plane no face holds the receiver: unshadowed, as
    // the clipped projection was before.
    if (major >= u_point_shadow.params.w)
    {
        return 1.0;
    }

    // The two axes spanning the face the fragment lands on. A face
    // texel spans 2 * major / size world units at the fragment's
    // distance, so the taps step by that much along them.
    vec3 u;
    vec3 v;
    if (a.x >= a.y && a.x >= a.z)
    {
        u = vec3(0.0, 1.0, 0.0);
        v = vec3(0.0, 0.0, 1.0);
    }
    else if (a.y >= a.z)
    {
        u = vec3(1.0, 0.0, 0.0);
        v = vec3(0.0, 0.0, 1.0);
    }
    else
    {
        u = vec3(1.0, 0.0, 0.0);
        v = vec3(0.0, 1.0, 0.0);
    }
    float texel = 2.0 * major / float(textureSize(pointShadowMap, 0).x);

    float bias = max(u_point_shadow.params.y * (1.0 - dot(N, L)), u_point_shadow.params.y * 0.1);
    float lit = 0.0;
    for (int x = -1; x <= 1; ++x)
    {
        for (int y = -1; y <= 1; ++y)
        {
            vec3 dir = toFrag + (float(x) * u + float(y) * v) * texel;
            float closest = texture(pointShadowMap, dir).r;
            float receiver = point_receiver_depth(toFrag, dir);
            lit += (receiver - bias > closest) ? 0.0 : 1.0;
        }
    }
    return lit / 9.0;
}

// Spot shadow term for the fragment at worldPosition, lit by spot light
// lightIndex along L with shading normal N: the light's tile of the atlas,
// if it has one, through its perspective projection, with a 5x5 PCF kernel
// one tile texel apart.
float spot_shadow(vec3 worldPosition, int lightIndex, vec3 N, vec3 L)
{
    int tileIndex = local_shadow_tile(spot_light(lightIndex));
    if (tileIndex < 0)
    {
        return 1.0;
    }
    ShadowTile tile = shadow_tiles[tileIndex];
    vec3 coord = shadow_tile_coord(tile, worldPosition);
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
            float closest = shadow_atlas_depth(tile, coord.xy + vec2(x, y) * texel);
            lit += (coord.z - bias > closest) ? 0.0 : 1.0;
        }
    }
    return lit / 25.0;
}

#endif // AE_SHADOWS_GLSL
