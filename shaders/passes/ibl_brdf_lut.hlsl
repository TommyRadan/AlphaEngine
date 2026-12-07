// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// Split-sum environment BRDF integration into the r and g channels of a 2D
// table, and the sheen lobe's directional albedo into its b channel. The
// geometry term uses the IBL remap k = a^2 / 2, which is why it is not
// the direct-lighting geometry_schlick_ggx from include/brdf.hlsli. The
// lit shading reads the sheen's albedo from the shading tables alone
// (rendering_engine/lighting/shading_tables.hpp); the environment probe's
// own table carries it unread.

#include "include/ibl_common.hlsli"
#include "include/sheen.hlsli"

[[vk::binding(0, 0)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> outLut;

float geometry_schlick_ggx(float nDotX, float roughness)
{
    float a = roughness;
    float k = (a * a) / 2.0;
    return nDotX / (nDotX * (1.0 - k) + k);
}

float geometry_smith(float3 N, float3 V, float3 L, float roughness)
{
    return geometry_schlick_ggx(max(dot(N, V), 0.0), roughness) * geometry_schlick_ggx(max(dot(N, L), 0.0), roughness);
}

float2 integrate_brdf(float nDotV, float roughness)
{
    float3 V = float3(sqrt(1.0 - nDotV * nDotV), 0.0, nDotV);
    float3 N = float3(0.0, 0.0, 1.0);
    float scale = 0.0;
    float bias = 0.0;
    const uint SAMPLE_COUNT = 1024u;
    for (uint i = 0u; i < SAMPLE_COUNT; ++i)
    {
        float2 xi = hammersley(i, SAMPLE_COUNT);
        float3 H = importance_sample_ggx(xi, N, roughness);
        float3 L = normalize(2.0 * dot(V, H) * H - V);
        float nDotL = max(L.z, 0.0);
        float nDotH = max(H.z, 0.0);
        float vDotH = max(dot(V, H), 0.0);
        if (nDotL > 0.0)
        {
            float g = geometry_smith(N, V, L, roughness);
            float gVis = (g * vDotH) / (nDotH * nDotV);
            float fc = pow(1.0 - vDotH, 5.0);
            scale += (1.0 - fc) * gVis;
            bias += fc * gVis;
        }
    }
    return float2(scale, bias) / float(SAMPLE_COUNT);
}

// The directional albedo of the sheen lobe (include/sheen.hlsli) at N.V
// for a perceptual sheen roughness, clamped as the lit shading clamps it:
// what a white sheen reflects of a uniform, unit environment, integrated
// over the hemisphere of light directions sampled uniformly, and at most
// 1: Neubelt's visibility does not conserve energy at grazing angles,
// where a smooth sheen's integral rises past 1.
float integrate_sheen_albedo(float nDotV, float roughness)
{
    roughness = max(roughness, AE_SHEEN_MIN_ROUGHNESS);
    float3 V = float3(sqrt(1.0 - nDotV * nDotV), 0.0, nDotV);
    float albedo = 0.0;
    const uint SAMPLE_COUNT = 1024u;
    for (uint i = 0u; i < SAMPLE_COUNT; ++i)
    {
        float2 xi = hammersley(i, SAMPLE_COUNT);
        float cosTheta = 1.0 - xi.x;
        float sinTheta = sqrt(max(1.0 - cosTheta * cosTheta, 0.0));
        float phi = 2.0 * PI * xi.y;
        float3 L = float3(sinTheta * cos(phi), sinTheta * sin(phi), cosTheta);
        float3 H = normalize(V + L);
        albedo += sheen_distribution_charlie(H.z, roughness) * sheen_visibility_neubelt(cosTheta, nDotV) * cosTheta;
    }
    // The uniform hemisphere's density is 1 / (2 pi).
    return min(albedo * 2.0 * PI / float(SAMPLE_COUNT), 1.0);
}

// The table's side, in texels: it fills the first SIZE x SIZE texels of
// its target, the environment probe's whole table or the first tile of the
// shading tables (rendering_engine/lighting/shading_tables.hpp).
static const int SIZE = 64;

[numthreads(8, 8, 1)]
void cs_main(uint3 dispatch_id : SV_DispatchThreadID)
{
    int2 size = int2(SIZE, SIZE);
    int2 p = int2(dispatch_id.xy);
    if (p.x >= size.x || p.y >= size.y)
    {
        return;
    }
    float2 uv = (float2(p) + 0.5) / float2(size);
    float2 result = integrate_brdf(uv.x, uv.y);
    outLut[p] = float4(result, integrate_sheen_albedo(uv.x, uv.y), 1.0);
}
