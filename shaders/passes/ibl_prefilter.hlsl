// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// Prefiltered specular: GGX importance sampling per output texel, with a
// mip bias on the source lookup to suppress fireflies, written into the
// cube's faces as layers of a 2D array (z = face). One dispatch per mip
// level supplies the roughness via the Params block.

#include "include/ibl_common.hlsli"
#include "include/bindings.hlsli"

[[vk::binding(0, 0)]] TextureCube envMap;
[[vk::binding(0 + BINDING_SAMPLER_OFFSET, 0)]] SamplerState envMap_sampler;
[[vk::binding(1, 0)]] [[vk::image_format("rgba16f")]] RWTexture2DArray<float4> outPrefiltered;

struct Params
{
    float4 data; // x roughness, y source resolution
};

[[vk::binding(2, 0)]] ConstantBuffer<Params> u;

float distribution_ggx(float nDotH, float roughness)
{
    float a = roughness * roughness;
    float a2 = a * a;
    float d = (nDotH * nDotH * (a2 - 1.0) + 1.0);
    return a2 / (PI * d * d);
}

[numthreads(8, 8, 1)]
void cs_main(uint3 dispatch_id : SV_DispatchThreadID)
{
    uint width;
    uint height;
    uint faces;
    outPrefiltered.GetDimensions(width, height, faces);
    int2 size = int2(width, height);
    int2 p = int2(dispatch_id.xy);
    int face = int(dispatch_id.z);
    if (p.x >= size.x || p.y >= size.y)
    {
        return;
    }
    float roughness = u.data.x;
    float resolution = u.data.y;
    float2 uv = (float2(p) + 0.5) / float2(size);
    float3 N = dir_for_face(face, uv);
    float3 V = N;

    const uint SAMPLE_COUNT = 1024u;
    float3 prefiltered = (float3)0.0;
    float totalWeight = 0.0;
    for (uint i = 0u; i < SAMPLE_COUNT; ++i)
    {
        float2 xi = hammersley(i, SAMPLE_COUNT);
        float3 H = importance_sample_ggx(xi, N, roughness);
        float3 L = normalize(2.0 * dot(V, H) * H - V);
        float nDotL = max(dot(N, L), 0.0);
        if (nDotL > 0.0)
        {
            float nDotH = max(dot(N, H), 0.0);
            float hDotV = max(dot(H, V), 0.0);
            float d = distribution_ggx(nDotH, roughness);
            float pdf = (d * nDotH / (4.0 * hDotV)) + 0.0001;
            float saTexel = 4.0 * PI / (6.0 * resolution * resolution);
            float saSample = 1.0 / (float(SAMPLE_COUNT) * pdf + 0.0001);
            float mip = roughness == 0.0 ? 0.0 : 0.5 * log2(saSample / saTexel);
            prefiltered += envMap.SampleLevel(envMap_sampler, L, mip).rgb * nDotL;
            totalWeight += nDotL;
        }
    }
    prefiltered = prefiltered / max(totalWeight, 0.001);
    outPrefiltered[int3(p, face)] = float4(prefiltered, 1.0);
}
