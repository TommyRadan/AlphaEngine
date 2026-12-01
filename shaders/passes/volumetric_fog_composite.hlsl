// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include "include/bindings.hlsli"
#include "include/texture_size.hlsli"
#include "include/fullscreen.hlsli"

// Volumetric fog, stage 3 of 3 (volumetric_fog_pass): emits the
// upsampled fog (in-scattered light in rgb, transmittance in a) over the
// HDR scene colour. The pipeline blends (one, src_alpha) and writes only
// rgb, so the target becomes scene * transmittance + in-scattered light
// and its alpha is left alone. The fog target matches the scene target's
// size, so each pixel fetches its own texel.

[[vk::binding(0, 0)]] Texture2D fog;
[[vk::binding(0 + BINDING_SAMPLER_OFFSET, 0)]] SamplerState fog_sampler;

float4 ps_main(fullscreen_varyings input) : SV_Target0
{
    int2 size = texture_size(fog, 0);
    return fog.Load(int3(min(((int2)(input.texCoord * ((float2)(size)))), size - 1), 0));
}
