// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include "include/bindings.hlsli"
#include "include/depth_of_field.hlsli"
#include "include/depth_utils.hlsli"
#include "include/fullscreen.hlsli"
#include "include/texture_size.hlsli"

// Depth of field, composite (depth_of_field_pass): lays the half-resolution
// fields over the scene colour, in place, as one premultiplied layer the
// pass's blend puts over it (dst = src.rgb + dst.rgb * (1 - src.a)).
//
// The pixel's own circle of confusion, from the nearest scene depth of the
// 3x3 depth texels around it (stable while the jittered depth moves under a
// foreground edge), decides how much of the far field replaces the sharp
// image: none in focus, all of it from a texel's blur on. The far field is
// upsampled from the four half-resolution texels around the pixel among
// those behind the focus only, so a sharp pixel at a silhouette never takes
// the blurred background's colour; the near field, premultiplied, is
// filtered over a slightly wider footprint, which softens its upsampled
// edge, and laid over everything.

[[vk::binding(0, 0)]] Texture2D farField;
[[vk::binding(0 + BINDING_SAMPLER_OFFSET, 0)]] SamplerState farField_sampler;
[[vk::binding(1, 0)]] Texture2D nearField;
[[vk::binding(1 + BINDING_SAMPLER_OFFSET, 0)]] SamplerState nearField_sampler;
[[vk::binding(2, 0)]] Texture2D sceneDepth;
[[vk::binding(2 + BINDING_SAMPLER_OFFSET, 0)]] SamplerState sceneDepth_sampler;

float4 ps_main(fullscreen_varyings input) : SV_Target0
{
    float2 uv = input.texCoord;

    int2 depthSize = texture_size(sceneDepth, 0);
    int2 depthTexel = clamp((int2)(uv * (float2)depthSize), int2(0, 0), depthSize - 1);
    float nearest = DEPTH_FAR;
    for (int y = -1; y <= 1; ++y)
    {
        for (int x = -1; x <= 1; ++x)
        {
            int2 texel = clamp(depthTexel + int2(x, y), int2(0, 0), depthSize - 1);
            nearest = depth_nearest(nearest, sceneDepth.Load(int3(texel, 0)).r);
        }
    }
    float radius = dof_radius(nearest);

    // The far field: bilinear among the texels behind the focus.
    int2 halfSize = texture_size(farField, 0);
    float2 position = uv * (float2)halfSize - 0.5;
    int2 base = (int2)floor(position);
    float2 f = position - (float2)base;
    float3 farColor = float3(0.0, 0.0, 0.0);
    float farWeight = 0.0;
    for (int ty = 0; ty < 2; ++ty)
    {
        for (int tx = 0; tx < 2; ++tx)
        {
            int2 texel = clamp(base + int2(tx, ty), int2(0, 0), halfSize - 1);
            float4 value = farField.Load(int3(texel, 0));
            float bilinear = (tx == 0 ? 1.0 - f.x : f.x) * (ty == 0 ? 1.0 - f.y : f.y);
            float weight = bilinear * saturate(2.0 * value.a - 1.0);
            farColor += value.rgb * weight;
            farWeight += weight;
        }
    }
    float farBlend = 0.0;
    if (farWeight > 1.0e-4)
    {
        farColor /= farWeight;
        farBlend = smoothstep(0.25, 1.0, radius);
    }

    // The near field: four bilinear taps half a texel apart.
    float2 texelSize = 1.0 / (float2)texture_size(nearField, 0);
    float4 nearLayer = nearField.SampleLevel(nearField_sampler, uv + float2(-0.5, -0.5) * texelSize, 0.0);
    nearLayer += nearField.SampleLevel(nearField_sampler, uv + float2(0.5, -0.5) * texelSize, 0.0);
    nearLayer += nearField.SampleLevel(nearField_sampler, uv + float2(-0.5, 0.5) * texelSize, 0.0);
    nearLayer += nearField.SampleLevel(nearField_sampler, uv + float2(0.5, 0.5) * texelSize, 0.0);
    nearLayer *= 0.25;

    float3 color = farColor * farBlend * (1.0 - nearLayer.a) + nearLayer.rgb;
    float coverage = 1.0 - (1.0 - farBlend) * (1.0 - nearLayer.a);
    return float4(color, coverage);
}
