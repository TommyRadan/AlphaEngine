// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// Copies the scene depth into the first level of the depth pyramid (see
// rendering_engine::depth_pyramid), one invocation per texel.

#include "include/bindings.hlsli"

[[vk::binding(BINDING_DEPTH_PYRAMID_SOURCE, 0)]] Texture2D sourceTexture;
[[vk::binding(BINDING_DEPTH_PYRAMID_SOURCE + BINDING_SAMPLER_OFFSET, 0)]] SamplerState sourceSampler;
[[vk::binding(BINDING_DEPTH_PYRAMID_TARGET, 0)]] [[vk::image_format("r32f")]] RWTexture2D<float> target;

[numthreads(8, 8, 1)]
void cs_main(uint3 dispatch_id : SV_DispatchThreadID)
{
    int2 texel = int2(dispatch_id.xy);
    uint width;
    uint height;
    target.GetDimensions(width, height);
    if (any(texel >= int2(width, height)))
    {
        return;
    }
    target[texel] = sourceTexture.Load(int3(texel, 0)).r;
}
