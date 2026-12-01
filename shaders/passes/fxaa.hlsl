// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include "include/bindings.hlsli"
#include "include/fullscreen.hlsli"

// The canonical compact FXAA (Timothy Lottes, NVIDIA whitepaper),
// operating on the gamma-encoded LDR image tonemap leaves behind. A 3x3
// luma neighbourhood around the centre texel chooses the edge direction;
// two pairs of bilinear taps along that direction give a narrow (rgbA)
// and a wider (rgbB) blend, and the wider one is kept only while its
// luma stays inside the local min/max so high-contrast detail is not
// over-smeared. clamp_edge sampling on the LDR render-target texture
// keeps the off-centre taps well-defined at the borders, and its linear
// filter is what makes the sub-texel taps actually average neighbours.
//
// u_fxaa.rcp_frame.xy is (1/width, 1/height), the per-texel step the
// edge search walks by, baked once at construction.

[[vk::binding(0, 0)]] Texture2D ldrColor;
[[vk::binding(0 + BINDING_SAMPLER_OFFSET, 0)]] SamplerState ldrColor_sampler;

struct Fxaa
{
    float4 rcp_frame; // xy = 1/resolution, zw unused
};

[[vk::binding(1, 0)]] ConstantBuffer<Fxaa> u_fxaa;

// Largest distance, in texels, the edge blend may reach.
static const float span_max = 8.0;
// Scales the neighbourhood luma into the directional reduce term so
// near-uniform regions stop searching; the floor keeps the divide
// below well-conditioned on a perfectly flat patch.
static const float reduce_mul = 1.0 / 8.0;
static const float reduce_min = 1.0 / 128.0;

float4 ps_main(fullscreen_varyings input) : SV_Target0
{
    float2 inv = u_fxaa.rcp_frame.xy;

    float3 rgb_m = ldrColor.Sample(ldrColor_sampler, input.texCoord).rgb;
    float3 rgb_nw = ldrColor.Sample(ldrColor_sampler, input.texCoord + float2(-1.0, -1.0) * inv).rgb;
    float3 rgb_ne = ldrColor.Sample(ldrColor_sampler, input.texCoord + float2(1.0, -1.0) * inv).rgb;
    float3 rgb_sw = ldrColor.Sample(ldrColor_sampler, input.texCoord + float2(-1.0, 1.0) * inv).rgb;
    float3 rgb_se = ldrColor.Sample(ldrColor_sampler, input.texCoord + float2(1.0, 1.0) * inv).rgb;

    const float3 luma_weights = float3(0.299, 0.587, 0.114);
    float luma_m = dot(rgb_m, luma_weights);
    float luma_nw = dot(rgb_nw, luma_weights);
    float luma_ne = dot(rgb_ne, luma_weights);
    float luma_sw = dot(rgb_sw, luma_weights);
    float luma_se = dot(rgb_se, luma_weights);

    float luma_min = min(luma_m, min(min(luma_nw, luma_ne), min(luma_sw, luma_se)));
    float luma_max = max(luma_m, max(max(luma_nw, luma_ne), max(luma_sw, luma_se)));

    // Edge direction is the gradient of the corner lumas, rotated
    // 90 degrees so the blend runs *along* the edge, not across it.
    float2 dir;
    dir.x = -((luma_nw + luma_ne) - (luma_sw + luma_se));
    dir.y = ((luma_nw + luma_sw) - (luma_ne + luma_se));

    float dir_reduce = max((luma_nw + luma_ne + luma_sw + luma_se) * (0.25 * reduce_mul), reduce_min);
    float rcp_dir_min = 1.0 / (min(abs(dir.x), abs(dir.y)) + dir_reduce);
    dir = clamp(dir * rcp_dir_min, ((float2)(-span_max)), ((float2)(span_max))) * inv;

    // Narrow blend: the two inner taps (+/- 1/6 of the span).
    float3 rgb_a = 0.5 * (ldrColor.Sample(ldrColor_sampler, input.texCoord + dir * (1.0 / 3.0 - 0.5)).rgb +
                        ldrColor.Sample(ldrColor_sampler, input.texCoord + dir * (2.0 / 3.0 - 0.5)).rgb);
    // Wider blend: average in the two outer taps (+/- 1/2 of span).
    float3 rgb_b = rgb_a * 0.5 + 0.25 * (ldrColor.Sample(ldrColor_sampler, input.texCoord + dir * -0.5).rgb +
                                       ldrColor.Sample(ldrColor_sampler, input.texCoord + dir * 0.5).rgb);

    float luma_b = dot(rgb_b, luma_weights);
    if (luma_b < luma_min || luma_b > luma_max)
    {
        return float4(rgb_a, 1.0);
    }
    else
    {
        return float4(rgb_b, 1.0);
    }
}
