// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include "include/bindings.hlsli"
#include "include/fullscreen.hlsli"

// One direction of the separable Gaussian the UI pass blurs a panel's
// backdrop with (rendering_engine::ui_pass; ui_backdrop_weight in
// rendering_engine/passes/ui_backdrop.hpp weighs its taps): each output texel the
// source at its texture coordinate and at u_blur.taps steps of
// u_blur.direction either side, weighted by a Gaussian of deviation
// u_blur.sigma steps. The first pass reads the composition target at half
// its resolution, each bilinear sample averaging four of its texels; the
// second blurs the first's result along the other axis.

[[vk::binding(0, 0)]] Texture2D source;
[[vk::binding(0 + BINDING_SAMPLER_OFFSET, 0)]] SamplerState source_sampler;

struct Blur
{
    float2 direction;
    float sigma;
    float taps;
};

[[vk::binding(1, 0)]] ConstantBuffer<Blur> u_blur;

float4 ps_main(fullscreen_varyings input) : SV_Target0
{
    float4 sum = source.SampleLevel(source_sampler, input.texCoord, 0.0);
    float total = 1.0;
    int taps = (int)u_blur.taps;
    for (int step = 1; step <= taps; ++step)
    {
        float weight = exp(-float(step * step) / (2.0 * u_blur.sigma * u_blur.sigma));
        float2 offset = u_blur.direction * float(step);
        sum += weight * (source.SampleLevel(source_sampler, input.texCoord + offset, 0.0) +
                         source.SampleLevel(source_sampler, input.texCoord - offset, 0.0));
        total += 2.0 * weight;
    }
    return sum / total;
}
