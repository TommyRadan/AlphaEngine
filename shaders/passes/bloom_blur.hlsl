// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include "include/bindings.hlsli"
#include "include/fullscreen.hlsli"

// Separable Gaussian. offset.xy is the per-tap texel step along the blur
// axis (horizontal or vertical), baked from the source texture's texel
// size. Nine taps (centre + four mirrored pairs) with the standard
// sigma-2 weights. clamp_edge sampling on the render-target textures
// keeps the kernel well-defined at the borders.

[[vk::binding(0, 0)]] Texture2D src;
[[vk::binding(0 + BINDING_SAMPLER_OFFSET, 0)]] SamplerState src_sampler;

struct Blur
{
    float4 offset; // xy texel step per tap, zw unused
};

[[vk::binding(1, 0)]] ConstantBuffer<Blur> u_blur;

float4 ps_main(fullscreen_varyings input) : SV_Target0
{
    const float weight[5] = {0.227027, 0.1945946, 0.1216216, 0.054054, 0.016216};
    float2 texelStep = u_blur.offset.xy;

    float3 result = src.Sample(src_sampler, input.texCoord).rgb * weight[0];
    for (int i = 1; i < 5; ++i)
    {
        result += src.Sample(src_sampler, input.texCoord + texelStep * float(i)).rgb * weight[i];
        result += src.Sample(src_sampler, input.texCoord - texelStep * float(i)).rgb * weight[i];
    }

    return float4(result, 1.0);
}
