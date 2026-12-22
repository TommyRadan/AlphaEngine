// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// Projected box decals (rendering_engine/decals/decal.hpp): the view's
// Decal records, mirroring rendering_engine::gpu_decal, which the light
// cluster pass's kernel bins into the light clusters (each cluster's z and
// w), and the blend the lit materials run per fragment over its cluster's
// decals, in the order the records were packed (ascending sort order).
#ifndef AE_DECALS_HLSLI
#define AE_DECALS_HLSLI

#include "include/bindings.hlsli"
#include "include/light_clusters.hlsli"

// The bits of Decal.info.y: which maps the decal's atlas layer holds.
#define DECAL_MAP_ALBEDO 1u
#define DECAL_MAP_NORMAL 2u
#define DECAL_MAP_SURFACE 4u

struct Decal
{
    // The world-to-box matrix's rows: the decal's unit box coordinates of
    // a world position, inside the box within [-0.5, 0.5].
    float4 worldToBox[3];
    // The box's half axes in the world: its X (the direction it projects
    // along), Y and Z.
    float4 axes[3];
    // xyz the box's centre, w the opacity (colour alpha times the distance
    // fade).
    float4 centre;
    // rgb the albedo tint, a the albedo strength.
    float4 color;
    // x normal strength, y surface strength, z roughness, w metalness.
    float4 params;
    // x the cosine of the angle fade's start, y of its end.
    float4 fade;
    // x the atlas layer of its albedo map (the normal and surface maps
    // follow it), y the maps it holds (DECAL_MAP_*).
    uint4 info;
};

[[vk::binding(BINDING_DECALS, 0)]] StructuredBuffer<Decal> decals;

#ifndef LIGHT_CLUSTERS_WRITE
// The decal atlas (rendering_engine::decal_atlas): three layers per set of
// decal maps (albedo, normal, surface), each with its full mip chain.
[[vk::binding(BINDING_DECAL_ATLAS, 0)]] Texture2DArray decal_atlas;
[[vk::binding(BINDING_DECAL_ATLAS + BINDING_SAMPLER_OFFSET, 0)]] SamplerState decal_atlas_sampler;

// The surface a lit material shades, which the decals blend into.
struct DecalSurface
{
    float3 albedo;
    float3 normal; // the shading normal, unit length
    float roughness;
    float metalness;
};

// How much a surface whose normal makes the cosine `facing` with the
// direction back toward the decal takes it: 1 from the fade's start
// cosine up, falling to 0 at its end cosine. The twin of
// rendering_engine::decal_angle_fade.
float decal_angle_fade(float facing, float2 cosines)
{
    float range = cosines.x - cosines.y;
    if (range > 1e-5)
    {
        return saturate((facing - cosines.y) / range);
    }
    return facing >= cosines.y ? 1.0 : 0.0;
}

// Blends one decal into surface where worldPosition lies in its box. A
// function of its own that returns early, rather than a loop body that
// continues: llvmpipe hangs on a fragment loop that continues past the
// atlas lookups.
void apply_decal(Decal decal,
                 float3 worldPosition,
                 float3 positionDx,
                 float3 positionDy,
                 float3 geometricNormal,
                 inout DecalSurface surface)
{
    float4 position = float4(worldPosition, 1.0);
    float3 local = float3(dot(decal.worldToBox[0], position),
                          dot(decal.worldToBox[1], position),
                          dot(decal.worldToBox[2], position));
    if (any(abs(local) > 0.5))
    {
        return;
    }

    // The decal shines along its X axis, so a surface facing it has its
    // normal along -X.
    float3 forward = normalize(decal.axes[0].xyz);
    float coverage = decal.centre.w * decal_angle_fade(dot(geometricNormal, -forward), decal.fade.xy);
    if (coverage <= 0.0)
    {
        return;
    }

    // The image's right is the box's -Y and its up the box's +Z; the
    // texture's v runs down the image.
    float2 uv = float2(0.5 - local.y, 0.5 - local.z);
    float2 uvDx = -float2(dot(decal.worldToBox[1].xyz, positionDx), dot(decal.worldToBox[2].xyz, positionDx));
    float2 uvDy = -float2(dot(decal.worldToBox[1].xyz, positionDy), dot(decal.worldToBox[2].xyz, positionDy));
    float3 atlasCoord = float3(uv, float(decal.info.x));
    float3 normalCoord = float3(uv, float(decal.info.x + 1u));
    float3 surfaceCoord = float3(uv, float(decal.info.x + 2u));
    uint maps = decal.info.y;

    float4 albedo = float4(1.0, 1.0, 1.0, 1.0);
    if ((maps & DECAL_MAP_ALBEDO) != 0u)
    {
        albedo = decal_atlas.SampleGrad(decal_atlas_sampler, atlasCoord, uvDx, uvDy);
    }
    coverage *= albedo.a;
    surface.albedo = lerp(surface.albedo, albedo.rgb * decal.color.rgb, saturate(coverage * decal.color.a));

    if ((maps & DECAL_MAP_NORMAL) != 0u)
    {
        // The image's tangent frame laid on the surface: its right and up
        // made perpendicular to the normal, the up flipped where the
        // surface is seen through its back.
        float3 sampled =
            decal_atlas.SampleGrad(decal_atlas_sampler, normalCoord, uvDx, uvDy).xyz * 2.0 - 1.0;
        float3 N = surface.normal;
        float3 right = -decal.axes[1].xyz;
        float3 T = right - N * dot(N, right);
        float lengthT = length(T);
        if (lengthT > 1e-5)
        {
            T /= lengthT;
            float3 B = cross(N, T);
            B = dot(B, decal.axes[2].xyz) < 0.0 ? -B : B;
            float3 projected = normalize(sampled.x * T + sampled.y * B + sampled.z * N);
            surface.normal = normalize(lerp(N, projected, saturate(coverage * decal.params.x)));
        }
    }

    float roughness = decal.params.z;
    float metalness = decal.params.w;
    if ((maps & DECAL_MAP_SURFACE) != 0u)
    {
        float3 packed = decal_atlas.SampleGrad(decal_atlas_sampler, surfaceCoord, uvDx, uvDy).rgb;
        roughness *= packed.g;
        metalness *= packed.b;
    }
    float surfaceWeight = saturate(coverage * decal.params.y);
    surface.roughness = lerp(surface.roughness, roughness, surfaceWeight);
    surface.metalness = lerp(surface.metalness, metalness, surfaceWeight);
}

// Blends the decals of the cluster holding worldPosition into surface, in
// blend order. geometricNormal is the surface's interpolated normal, which
// the angle fade compares with each decal's direction. Called in uniform
// control flow: it takes the position's screen derivatives for the atlas
// lookups, which the loop then makes with explicit gradients. The reduced
// lit path (AE_REDUCED_LIT, include/lit_shading.hlsli) draws no decal.
void apply_decals(float3 worldPosition, float3 geometricNormal, inout DecalSurface surface)
{
#ifndef AE_REDUCED_LIT
    float3 positionDx = ddx(worldPosition);
    float3 positionDy = ddy(worldPosition);
    float3 viewPosition = mul(u_light_clusters.view, float4(worldPosition, 1.0)).xyz;
    uint2 cluster = light_clusters[light_cluster_index(viewPosition)].zw;
    for (uint k = 0u; k < cluster.y; ++k)
    {
        apply_decal(decals[light_cluster_indices[cluster.x + k]], worldPosition, positionDx, positionDy,
                    geometricNormal, surface);
    }
#endif
}
#endif

#endif // AE_DECALS_HLSLI
