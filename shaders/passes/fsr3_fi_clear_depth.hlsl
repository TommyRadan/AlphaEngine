// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// Resets a depth image the FSR 3 frame interpolation kernels keep the
// nearest depth of in each texel to the far plane, which their atomic
// maximum starts from, as FidelityFX clears it each frame.

#include "include/bindings.hlsli"
#include "include/depth_utils.hlsli"

[[vk::binding(BINDING_FSR3_FI_RW_CLEAR_DEPTH, 0)]] [[vk::image_format("r32ui")]] RWTexture2D<uint> rw_depth;

[numthreads(8, 8, 1)]
void cs_main(uint3 id : SV_DispatchThreadID)
{
    uint width;
    uint height;
    rw_depth.GetDimensions(width, height);
    if (id.x < width && id.y < height)
    {
        rw_depth[id.xy] = asuint(DEPTH_FAR);
    }
}
