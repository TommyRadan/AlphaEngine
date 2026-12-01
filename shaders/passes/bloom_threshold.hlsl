// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include "include/bindings.hlsli"
#include "include/fullscreen.hlsli"

// Bright-pass: extract pixels above the threshold with a soft knee.
// params packs (threshold, knee, 2*knee, 1/(4*knee)) so the knee curve
// costs no per-pixel divides. The original colour is preserved and
// merely scaled by its contribution, so a bloomed highlight keeps its
// hue.

[[vk::binding(0, 0)]] Texture2D sceneColor;
[[vk::binding(0 + BINDING_SAMPLER_OFFSET, 0)]] SamplerState sceneColor_sampler;

struct Threshold
{
    float4 params; // x threshold, y knee, z 2*knee, w 1/(4*knee)
};

[[vk::binding(1, 0)]] ConstantBuffer<Threshold> u_threshold;

float4 ps_main(fullscreen_varyings input) : SV_Target0
{
    float3 color = sceneColor.Sample(sceneColor_sampler, input.texCoord).rgb;
    float brightness = max(color.r, max(color.g, color.b));

    float threshold = u_threshold.params.x;
    float knee = u_threshold.params.y;

    // Quadratic soft knee around the threshold, then the hard
    // cutoff above it; the larger of the two wins.
    float soft = clamp(brightness - threshold + knee, 0.0, u_threshold.params.z);
    soft = soft * soft * u_threshold.params.w;
    float contribution = max(soft, brightness - threshold);
    contribution /= max(brightness, 0.0001);

    return float4(color * contribution, 1.0);
}
