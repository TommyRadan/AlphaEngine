// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include "include/bindings.hlsli"
#include "include/depth_of_field.hlsli"
#include "include/fullscreen.hlsli"
#include "include/texture_size.hlsli"

// Depth of field, postfilter (depth_of_field_pass): a 3x3 tent over the far
// field fills the gaps between the kernel's taps, each neighbour weighted by
// how far behind the focus it lies, so a texel in focus never blurs into
// one that is not. A texel within half a texel of focus passes through.

[[vk::binding(0, 0)]] Texture2D farField;
[[vk::binding(0 + BINDING_SAMPLER_OFFSET, 0)]] SamplerState farField_sampler;

float4 ps_main(fullscreen_varyings input) : SV_Target0
{
    int2 pixel = (int2)input.position.xy;
    int2 size = texture_size(farField, 0);
    float4 centre = farField.Load(int3(pixel, 0));
    if (centre.a < 0.5)
    {
        return centre;
    }

    float3 sum = centre.rgb * 4.0;
    float weightSum = 4.0;
    for (int y = -1; y <= 1; ++y)
    {
        for (int x = -1; x <= 1; ++x)
        {
            if (x == 0 && y == 0)
            {
                continue;
            }
            int2 texel = clamp(pixel + int2(x, y), int2(0, 0), size - 1);
            float4 value = farField.Load(int3(texel, 0));
            float tent = (x == 0 || y == 0) ? 2.0 : 1.0;
            float weight = tent * saturate(2.0 * value.a - 1.0);
            sum += value.rgb * weight;
            weightSum += weight;
        }
    }
    return float4(sum / weightSum, centre.a);
}
