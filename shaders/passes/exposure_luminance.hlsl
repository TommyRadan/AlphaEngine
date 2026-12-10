// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include "include/bindings.hlsli"
#include "include/fullscreen.hlsli"

// Auto exposure (auto_exposure_pass), stage 1: meters the HDR image
// tonemap is about to map into a small LUMINANCE_SIZE x LUMINANCE_SIZE
// target, the first level of the reduction to one average. Each output
// texel stands for a LUMINANCE_SIZE-th of the image in each axis and meters
// a 4 x 4 grid of bilinear taps spread over that footprint, so the
// reduction sees the whole frame rather than a sparse subsample.
//
// It writes r = the mean of weight * log2 luminance over its taps and
// g = the mean weight, which the reduction averages alike, so the final
// ratio r / g is the log2 geometric mean luminance of the metered taps:
// a mean of logs, which a few bright highlights cannot drag up the way
// they would an arithmetic one. A tap with next to no light (luminance
// below 2^-10: the cleared background where nothing was drawn, or a NaN /
// infinite texel) weighs 0, so an empty backdrop does not drag the
// exposure up to its limit; every other tap weighs 1.

[[vk::binding(0, 0)]] Texture2D hdrColor;
[[vk::binding(0 + BINDING_SAMPLER_OFFSET, 0)]] SamplerState hdrColor_sampler;

// The pass bakes its target size in; the fallback only keeps the file
// compiling on its own.
#ifndef LUMINANCE_SIZE
#define LUMINANCE_SIZE 64
#endif

static const float MIN_LUMINANCE = 1.0 / 1024.0;

float4 ps_main(fullscreen_varyings input) : SV_Target0
{
    float2 footprint = ((float2)(1.0 / float(LUMINANCE_SIZE)));
    float weightedLog = 0.0;
    float weight = 0.0;
    for (int y = 0; y < 4; ++y)
    {
        for (int x = 0; x < 4; ++x)
        {
            float2 offset = (float2(float(x), float(y)) - 1.5) * 0.25 * footprint;
            float3 color = hdrColor.SampleLevel(hdrColor_sampler, input.texCoord + offset, 0.0).rgb;
            float luminance = dot(color, float3(0.2126, 0.7152, 0.0722));
            // NaN or infinity, from the bit pattern: WGSL has neither
            // isnan() nor isinf().
            if ((asuint(luminance) & 0x7fffffffu) >= 0x7f800000u || luminance < MIN_LUMINANCE)
            {
                continue;
            }
            weightedLog += log2(luminance);
            weight += 1.0;
        }
    }
    return float4(weightedLog / 16.0, weight / 16.0, 0.0, 1.0);
}
