// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include "include/bindings.hlsli"
#include "include/depth_of_field.hlsli"
#include "include/fullscreen.hlsli"
#include "include/texture_size.hlsli"

// Depth of field, far field (depth_of_field_pass): a texel behind the focus
// gathers the texels its bokeh kernel, scaled by its own blur, lands on. A
// tap counts where its own blur covers the texel (the tap's distance in the
// aperture's measure within its radius, with a texel's soft edge) and only
// if it lies behind the focus itself, so nothing sharp or in front of the
// focus bleeds into the blurred background behind it. Taps are point
// samples, so they never mix a foreground texel into a background one. A
// texel within half a texel of focus, or in front of it, keeps its colour.
// The alpha channel carries the texel's circle of confusion on.

[[vk::binding(0, 0)]] Texture2D setup;
[[vk::binding(0 + BINDING_SAMPLER_OFFSET, 0)]] SamplerState setup_sampler;

float4 ps_main(fullscreen_varyings input) : SV_Target0
{
    int2 pixel = (int2)input.position.xy;
    int2 size = texture_size(setup, 0);
    float4 centre = setup.Load(int3(pixel, 0));
    float radius = centre.a;
    if (radius < 0.5)
    {
        return centre;
    }

    float3 sum = centre.rgb;
    float weightSum = 1.0;
    uint count = dof_tap_count();
    for (uint i = 1; i < count; ++i)
    {
        float4 tap = u_dof.taps[i];
        float4 value = setup.Load(int3(dof_tap_texel(pixel, tap.xy * radius, size), 0));
        float weight = saturate(value.a - tap.z * radius + 1.0) * saturate(value.a);
        sum += value.rgb * weight;
        weightSum += weight;
    }
    return float4(sum / weightSum, radius);
}
