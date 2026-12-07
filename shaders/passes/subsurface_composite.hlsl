// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include "include/bindings.hlsli"
#include "include/fullscreen.hlsli"

// The screen-space subsurface diffusion, stage 3 of 3
// (subsurface_scattering_pass): writes the second stage's light, the
// blurred diffuse and the rest, over the scene colour where a scattering
// profile was (its alpha 1), with an alpha of 1, and leaves every other
// pixel as the scene pass wrote it. The target matches the scene colour's
// size, so each pixel fetches its own texel.

[[vk::binding(0, 0)]] Texture2D blurred;
[[vk::binding(0 + BINDING_SAMPLER_OFFSET, 0)]] SamplerState blurred_sampler;

float4 ps_main(fullscreen_varyings input) : SV_Target0
{
    float4 value = blurred.Load(int3(int2(input.position.xy), 0));
    if (value.a < 0.5)
    {
        discard;
    }
    return float4(value.rgb, 1.0);
}
