// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// Split-sum environment BRDF integration into a 2D rg table. The
// geometry term uses the IBL remap k = a^2 / 2, which is why it is not
// the direct-lighting geometry_schlick_ggx from include/brdf.hlsli.

#include "include/ibl_common.hlsli"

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
    outLut[p] = float4(result, 0.0, 1.0);
}
