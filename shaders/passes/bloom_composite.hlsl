// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include "include/bindings.hlsli"
#include "include/fullscreen.hlsli"

// Composite: scale a blurred mip by its weight and emit it. The pipeline
// blends additively (one, one) so each level accumulates on top of the
// scene already in the target.

[[vk::binding(0, 0)]] Texture2D bloomColor;
[[vk::binding(0 + BINDING_SAMPLER_OFFSET, 0)]] SamplerState bloomColor_sampler;

struct Composite
{
    float4 params; // x weight, yzw unused
};

[[vk::binding(1, 0)]] ConstantBuffer<Composite> u_composite;

float4 ps_main(fullscreen_varyings input) : SV_Target0
{
    float3 color = bloomColor.Sample(bloomColor_sampler, input.texCoord).rgb;
    return float4(color * u_composite.params.x, 1.0);
}
