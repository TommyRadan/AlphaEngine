// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include "include/bindings.hlsli"
#include "include/fullscreen.hlsli"

// The blurred backdrop of a panel (rendering_engine::ui_pass), drawn over
// the composition target before the panel: the blurred image at the
// pixel, covering the panel's rounded rect (u_backdrop.rect's corners in
// pixels, u_backdrop.params.x its corner radius), smoothed over a pixel as
// the ui material's shapes are. The pass's scissor keeps the fullscreen
// triangle to the rect's bounds.

[[vk::binding(0, 0)]] Texture2D blurred;
[[vk::binding(0 + BINDING_SAMPLER_OFFSET, 0)]] SamplerState blurred_sampler;

struct Backdrop
{
    float4 rect;
    float4 params;
};

[[vk::binding(1, 0)]] ConstantBuffer<Backdrop> u_backdrop;

float4 ps_main(fullscreen_varyings input) : SV_Target0
{
    float2 low = u_backdrop.rect.xy;
    float2 high = u_backdrop.rect.zw;
    float2 half_size = abs(high - low) * 0.5;
    float radius = clamp(u_backdrop.params.x, 0.0, min(half_size.x, half_size.y));
    float2 q = abs(input.position.xy - (low + high) * 0.5) - half_size + radius;
    float distance = length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - radius;
    float coverage = saturate(0.5 - distance);
    float3 color = blurred.SampleLevel(blurred_sampler, input.texCoord, 0.0).rgb;
    return float4(color, coverage);
}
