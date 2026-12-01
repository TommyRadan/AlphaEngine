// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include "include/bindings.hlsli"
#include "include/texture_size.hlsli"
#include "include/fullscreen.hlsli"

// Auto exposure (auto_exposure_pass), stage 2: one step of the metering
// reduction, a quarter of the source size in each axis. The output texel's
// centre sits on the middle corner of its 4 x 4 source block, so four
// bilinear taps one source texel away from it along each diagonal land
// exactly between 2 x 2 texel quads and average all sixteen texels with
// equal weight. Both channels are averaged: r (weight * log2 luminance)
// and g (weight), whose ratio the adaptation stage takes.

[[vk::binding(0, 0)]] Texture2D source;
[[vk::binding(0 + BINDING_SAMPLER_OFFSET, 0)]] SamplerState source_sampler;

float4 ps_main(fullscreen_varyings input) : SV_Target0
{
    float2 texel = 1.0 / ((float2)(texture_size(source, 0)));
    float2 sum = source.SampleLevel(source_sampler, input.texCoord + float2(-1.0, -1.0) * texel, 0.0).rg +
               source.SampleLevel(source_sampler, input.texCoord + float2(1.0, -1.0) * texel, 0.0).rg +
               source.SampleLevel(source_sampler, input.texCoord + float2(-1.0, 1.0) * texel, 0.0).rg +
               source.SampleLevel(source_sampler, input.texCoord + float2(1.0, 1.0) * texel, 0.0).rg;
    return float4(sum * 0.25, 0.0, 1.0);
}
