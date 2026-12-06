// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// Copies FSR 2's upscaled image, the colour of the history its
// accumulation writes as a storage image, into the target the passes
// after it read as the scene colour, texel for texel; the history's alpha
// is FSR 2's own and stays behind. See
// rendering_engine/passes/post/fsr2_pass.hpp.

#include "include/bindings.hlsli"
#include "include/fullscreen.hlsli"

[[vk::binding(0, 0)]] Texture2D upscaled;
[[vk::binding(0 + BINDING_SAMPLER_OFFSET, 0)]] SamplerState upscaled_sampler;

float4 ps_main(fullscreen_varyings input) : SV_Target0
{
    return float4(upscaled.Load(int3(int2(input.position.xy), 0)).rgb, 1.0);
}
