// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include "include/bindings.hlsli"
#include "include/fullscreen.hlsli"

// Auto exposure (auto_exposure_pass), stage 4: copies this frame's 1 x 1
// adaptation result into the history target the next frame's adaptation
// reads. A separate history keeps the result tonemap samples at one stable
// handle, where a ping-pong pair would make every consumer alternate
// between two.

[[vk::binding(0, 0)]] Texture2D adapted;
[[vk::binding(0 + BINDING_SAMPLER_OFFSET, 0)]] SamplerState adapted_sampler;

float4 ps_main(fullscreen_varyings input) : SV_Target0
{
    return adapted.Load(int3(int2(0, 0), 0));
}
