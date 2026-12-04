// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// Reflection probe capture, stage 3 (rendering_engine::reflection_probe_atlas):
// one mip of a probe's layer of the atlas from the capture cube, in the
// octahedral layout (include/reflection_probes.hlsli). Each texel looks
// along the direction it stores and gathers the cube through GGX importance
// sampling for the mip's roughness, as the environment probe's prefilter
// does (ibl_prefilter.hlsl), with a mip bias on the cube lookup so the few
// samples do not alias; mip 0, roughness 0, takes the cube as it is.

#include "include/bindings.hlsli"
#include "include/ibl_common.hlsli"
#include "include/reflection_probes.hlsli"

struct PrefilterParams
{
    float4 data; // x roughness, y atlas layer, z sample count, w the cube's face size
};

[[vk::binding(0, 0)]] TextureCube source;
[[vk::binding(0 + BINDING_SAMPLER_OFFSET, 0)]] SamplerState source_sampler;
[[vk::binding(1, 0)]] [[vk::image_format("rgba16f")]] RWTexture2DArray<float4> atlas;
[[vk::binding(2, 0)]] ConstantBuffer<PrefilterParams> u_prefilter;

float distribution_ggx(float nDotH, float roughness)
{
    float a = roughness * roughness;
    float a2 = a * a;
    float d = nDotH * nDotH * (a2 - 1.0) + 1.0;
    return a2 / (PI * d * d);
}

[numthreads(8, 8, 1)]
void cs_main(uint3 dispatch_id : SV_DispatchThreadID)
{
    uint width;
    uint height;
    uint layers;
    atlas.GetDimensions(width, height, layers);
    if (dispatch_id.x >= width || dispatch_id.y >= height)
    {
        return;
    }
    float roughness = u_prefilter.data.x;
    uint layer = uint(u_prefilter.data.y);
    uint sampleCount = max(uint(u_prefilter.data.z), 1u);
    float resolution = u_prefilter.data.w;
    float2 uv = (float2(dispatch_id.xy) + 0.5) / float2(width, height);
    float3 N = octahedral_decode(uv);

    float3 radiance;
    if (roughness <= 0.0)
    {
        radiance = source.SampleLevel(source_sampler, N, 0.0).rgb;
    }
    else
    {
        float3 V = N;
        float3 sum = (float3)0.0;
        float totalWeight = 0.0;
        float saTexel = 4.0 * PI / (6.0 * resolution * resolution);
        for (uint i = 0u; i < sampleCount; ++i)
        {
            float2 xi = hammersley(i, sampleCount);
            float3 H = importance_sample_ggx(xi, N, roughness);
            float3 L = normalize(2.0 * dot(V, H) * H - V);
            float nDotL = max(dot(N, L), 0.0);
            if (nDotL > 0.0)
            {
                float nDotH = max(dot(N, H), 0.0);
                float hDotV = max(dot(H, V), 0.0);
                float pdf = distribution_ggx(nDotH, roughness) * nDotH / (4.0 * hDotV) + 0.0001;
                float saSample = 1.0 / (float(sampleCount) * pdf + 0.0001);
                float mip = max(0.5 * log2(saSample / saTexel), 0.0);
                sum += source.SampleLevel(source_sampler, L, mip).rgb * nDotL;
                totalWeight += nDotL;
            }
        }
        radiance = sum / max(totalWeight, 0.001);
    }
    atlas[uint3(dispatch_id.xy, layer)] = float4(radiance, 1.0);
}
