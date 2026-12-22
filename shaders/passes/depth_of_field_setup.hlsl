// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include "include/bindings.hlsli"
#include "include/depth_of_field.hlsli"
#include "include/depth_utils.hlsli"
#include "include/fullscreen.hlsli"
#include "include/texture_size.hlsli"

// Depth of field, setup (depth_of_field_pass): each half-resolution texel
// takes the average of the 2x2 block of the image it stands for (one
// bilinear tap at the block's centre) and the circle of confusion of the
// nearest scene depth under it. The nearest, rather than one depth, keeps a
// foreground edge's blur in place while the jittered depth beneath it moves
// by a fraction of a pixel from frame to frame.

[[vk::binding(0, 0)]] Texture2D sceneColor;
[[vk::binding(0 + BINDING_SAMPLER_OFFSET, 0)]] SamplerState sceneColor_sampler;
[[vk::binding(1, 0)]] Texture2D sceneDepth;
[[vk::binding(1 + BINDING_SAMPLER_OFFSET, 0)]] SamplerState sceneDepth_sampler;

float4 ps_main(fullscreen_varyings input) : SV_Target0
{
    float3 color = sceneColor.SampleLevel(sceneColor_sampler, input.texCoord, 0.0).rgb;

    // The depth texels around the block's centre: its own 2x2 at the full
    // render scale, the nearest ones below it.
    int2 depthSize = texture_size(sceneDepth, 0);
    int2 base = (int2)floor(input.texCoord * (float2)depthSize - 0.5);
    float nearest = DEPTH_FAR;
    for (int y = 0; y < 2; ++y)
    {
        for (int x = 0; x < 2; ++x)
        {
            int2 texel = clamp(base + int2(x, y), int2(0, 0), depthSize - 1);
            nearest = depth_nearest(nearest, sceneDepth.Load(int3(texel, 0)).r);
        }
    }
    return float4(color, dof_radius(nearest));
}
