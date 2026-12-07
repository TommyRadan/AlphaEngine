// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include "include/bindings.hlsli"
#include "include/depth_of_field.hlsli"
#include "include/fullscreen.hlsli"
#include "include/texture_size.hlsli"

// Depth of field, tiles (depth_of_field_pass): each tile holds the widest
// near-field blur (the largest radius in front of the focus) of the
// DOF_TILE_SIZE x DOF_TILE_SIZE half-resolution texels it covers.

[[vk::binding(0, 0)]] Texture2D setup;
[[vk::binding(0 + BINDING_SAMPLER_OFFSET, 0)]] SamplerState setup_sampler;

float4 ps_main(fullscreen_varyings input) : SV_Target0
{
    int2 tile = (int2)input.position.xy;
    int2 size = texture_size(setup, 0);
    float widest = 0.0;
    for (int y = 0; y < DOF_TILE_SIZE; ++y)
    {
        for (int x = 0; x < DOF_TILE_SIZE; ++x)
        {
            int2 texel = min(tile * DOF_TILE_SIZE + int2(x, y), size - 1);
            widest = max(widest, -setup.Load(int3(texel, 0)).a);
        }
    }
    return float4(widest, 0.0, 0.0, 0.0);
}
