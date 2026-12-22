// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// Volumetric clouds, stage 3 of 3 (volumetric_clouds_pass): blends the
// view's cloud history over the sky. The fullscreen triangle is drawn at
// the far plane, as the sky is, with the depth test on, so the clouds land
// only where the scene left the far depth; the pipeline blends (one,
// src_alpha) and writes rgb, making the target sky * transmittance + the
// clouds' light. The history is a quarter of the target's size and read
// between its texels.

#include "include/bindings.hlsli"
#include "include/coordinates.hlsli"
#include "include/depth_utils.hlsli"

struct varyings
{
    float4 position : SV_Position;
    [[vk::location(0)]] float2 texCoord : TEXCOORD0;
};

[[vk::binding(0, 0)]] Texture2D clouds;
[[vk::binding(0 + BINDING_SAMPLER_OFFSET, 0)]] SamplerState clouds_sampler;

varyings vs_main([[vk::location(0)]] float2 position : POSITION)
{
    varyings output;
    output.texCoord = ndc_to_uv(position);
    output.position = float4(position, DEPTH_FAR, 1.0);
    return output;
}

float4 ps_main(varyings input) : SV_Target0
{
    return clouds.SampleLevel(clouds_sampler, input.texCoord, 0.0);
}
