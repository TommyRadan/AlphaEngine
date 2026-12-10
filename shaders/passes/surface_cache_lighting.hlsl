// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// Lights one card of the surface cache (rendering_engine/lighting/surface_cache.hpp)
// into its tile of the radiance atlas: a triangle over the viewport the tile
// is, each texel of the card's capture turned back into the world point and
// normal it saw (through the card's projection, inverted, and its proxy's
// world matrix) and given the light leaving it toward every direction alike:
// its emission, and its albedo times the scene's flat ambient and the
// diffuse light of the frame's directional, point and spot lights (the
// lit materials' albedo / pi lobe, include/brdf.hlsli), each through its
// shadow, as the lit materials and the volumetric fog read them through the
// scene's per-frame group at set 0. A texel no surface was captured into is
// black. The ndc the rasterizer gives each texel under the viewport is the
// one the capture drew it at, so no flip of the viewport's axes is assumed.

#include "include/bindings.hlsli"
#include "include/constants.hlsli"
#include "include/lights.hlsli"
#include "include/per_frame.hlsli"
#include "include/shadows.hlsli"

// std140, 144 bytes, mirroring rendering_engine::gpu_surface_card_light.
struct CardLight
{
    // Clip space of the card's capture to the mesh's object space.
    float4x4 cardToObject;
    // The proxy's world matrix.
    float4x4 world;
    // The tile's first texel in xy, the card's texels in zw.
    float4 tile;
};

[[vk::binding(0, 1)]] ConstantBuffer<CardLight> u_card;
[[vk::binding(1, 1)]] Texture2D<float4> cacheAlbedo;
[[vk::binding(2, 1)]] Texture2D<float4> cacheNormalDepth;
[[vk::binding(3, 1)]] Texture2D<float4> cacheEmission;

struct card_varyings
{
    float4 position : SV_Position;
    [[vk::location(0)]] float2 ndc : TEXCOORD0;
};

card_varyings vs_main(uint vertex : SV_VertexID)
{
    float2 uv = float2((vertex << 1) & 2, vertex & 2);
    card_varyings output;
    output.ndc = uv * 2.0 - 1.0;
    output.position = float4(output.ndc, 0.0, 1.0);
    return output;
}

float4 ps_main(card_varyings input) : SV_Target0
{
    int2 texel = int2(input.position.xy);
    float4 albedo = cacheAlbedo.Load(int3(texel, 0));
    if (albedo.a < 0.5)
    {
        return float4(0.0, 0.0, 0.0, 0.0);
    }
    float4 normalDepth = cacheNormalDepth.Load(int3(texel, 0));
    float3 emission = cacheEmission.Load(int3(texel, 0)).rgb;

    float4 object = mul(u_card.cardToObject, float4(input.ndc, normalDepth.w, 1.0));
    float3 p = mul(u_card.world, float4(object.xyz / object.w, 1.0)).xyz;
    // The normal matrix: the cofactors of the world matrix's upper 3x3,
    // signed by its determinant.
    float3x3 m = (float3x3)u_card.world;
    float3x3 cofactors = float3x3(cross(m[1], m[2]), cross(m[2], m[0]), cross(m[0], m[1]));
    float determinant = dot(m[0], cross(m[1], m[2]));
    float3 N = mul(cofactors, normalDepth.xyz) * (determinant < 0.0 ? -1.0 : 1.0);
    float length2 = dot(N, N);
    N = length2 > 1e-12 ? N * rsqrt(length2) : float3(0.0, 0.0, 1.0);

    float3 irradiance = u_lights.ambient.rgb * PI;
    for (int i = 0; i < u_lights.counts.x; ++i)
    {
        float3 L = normalize(-u_lights.directional[i].direction.xyz);
        float nDotL = max(dot(N, L), 0.0);
        if (nDotL <= 0.0)
        {
            continue;
        }
        float3 radiance = directional_light_color(i, p) * directional_shadow_transmittance(p, i);
        irradiance += radiance * nDotL * directional_shadow(p, i, N, L);
    }
    for (int i = 0; i < u_lights.counts.y; ++i)
    {
        LocalLight source = point_light(i);
        float3 toLight = source.position.xyz - p;
        float dist = length(toLight);
        float3 L = toLight / max(dist, 0.0001);
        float nDotL = max(dot(N, L), 0.0);
        float atten = point_attenuation(source, L, dist);
        if (atten <= 0.0 || nDotL <= 0.0)
        {
            continue;
        }
        irradiance += local_light_color(source, L, false) * atten * nDotL * point_shadow(p, i, N, L);
    }
    for (int i = 0; i < u_lights.counts.z; ++i)
    {
        LocalLight source = spot_light(i);
        float3 toLight = source.position.xyz - p;
        float dist = length(toLight);
        float3 L = toLight / max(dist, 0.0001);
        float nDotL = max(dot(N, L), 0.0);
        float atten = spot_attenuation(source, L, dist);
        if (atten <= 0.0 || nDotL <= 0.0)
        {
            continue;
        }
        irradiance += local_light_color(source, L, true) * atten * nDotL * spot_shadow(p, i, N, L);
    }

    return float4(albedo.rgb / PI * irradiance + emission, 1.0);
}
