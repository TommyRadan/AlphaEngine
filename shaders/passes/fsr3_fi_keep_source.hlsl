// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// Keeps the image FSR 3 frame interpolation worked from this frame for the
// next one, which interpolates between it and its own: FidelityFX's copy
// of the current interpolation source into the previous one.

#include "include/bindings.hlsli"

[[vk::binding(BINDING_FSR3_FI_CURRENT_SOURCE, 0)]] Texture2D<float4> r_current;
[[vk::binding(BINDING_FSR3_FI_RW_PREVIOUS_SOURCE, 0)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> rw_previous;

[numthreads(8, 8, 1)]
void cs_main(uint3 id : SV_DispatchThreadID)
{
    uint width;
    uint height;
    rw_previous.GetDimensions(width, height);
    if (id.x < width && id.y < height)
    {
        rw_previous[id.xy] = r_current[id.xy];
    }
}
