// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// FSR 2's first kernel: reduces the log luminance of the scene colour to
// the levels of FSR 2's luminance mip chain the accumulation reads (the
// level that tracks shading changes, and level 5 the reduction continues
// from) and to a 1 x 1 average, from which it keeps FSR 2's own auto
// exposure. One dispatch of FidelityFX's single-pass downsampler: the last
// work group to finish, found through a counter they share, reduces what
// the others wrote. See include/fsr2.hlsli.

#define FSR2_BIND_SRV_INPUT_COLOR
#define FSR2_BIND_UAV_SPD_GLOBAL_ATOMIC
#define FSR2_BIND_UAV_EXPOSURE_MIP_LUMA_CHANGE
#define FSR2_BIND_UAV_EXPOSURE_MIP_5
#define FSR2_BIND_UAV_AUTO_EXPOSURE

#include "include/fsr2.hlsli"
#include "vendor/fsr2/ffx_fsr2_common.h"

// The downsampler's constants (std140, 32 bytes): the levels it writes,
// its work-group count, the first work group's offset and the render size;
// filled by rendering_engine::fsr2_spd_setup.
struct fsr2_spd_constants
{
    uint mips;
    uint numWorkGroups;
    uint2 workGroupOffset;
    uint2 renderSize;
};

[[vk::binding(BINDING_FSR2_SPD_CONSTANTS, 0)]] ConstantBuffer<fsr2_spd_constants> u_fsr2_spd;

FfxUInt32 MipCount()
{
    return u_fsr2_spd.mips;
}

FfxUInt32 NumWorkGroups()
{
    return u_fsr2_spd.numWorkGroups;
}

FfxUInt32x2 WorkGroupOffset()
{
    return u_fsr2_spd.workGroupOffset;
}

FfxUInt32x2 SPD_RenderSize()
{
    return u_fsr2_spd.renderSize;
}

// The average luminance carried from frame to frame. A reset frame starts
// it over, as FSR 2 does by clearing it: the 1e8 average tells the
// reduction to take the frame's average as it is instead of easing toward
// it.
FfxFloat32x2 SPD_LoadExposureBuffer()
{
    if (FrameIndex() == 0)
    {
        return FfxFloat32x2(-1.0f, resetAutoExposureAverageSmoothing);
    }
    return rw_auto_exposure[FfxInt32x2(0, 0)];
}

void SPD_SetExposureBuffer(FfxFloat32x2 value)
{
    rw_auto_exposure[FfxInt32x2(0, 0)] = value;
}

FfxFloat32x4 SPD_LoadMipmap5(FfxInt32x2 iPxPos)
{
    return FfxFloat32x4(rw_img_mip_5[iPxPos], 0, 0, 0);
}

void SPD_SetMipmap(FfxInt32x2 iPxPos, FfxInt32 slice, FfxFloat32 value)
{
    if (slice == LumaMipLevelToUse())
    {
        rw_img_mip_shading_change[iPxPos] = value;
    }
    else if (slice == 5)
    {
        rw_img_mip_5[iPxPos] = value;
    }
}

void SPD_IncreaseAtomicCounter(inout FfxUInt32 spdCounter)
{
    InterlockedAdd(rw_spd_global_atomic[FfxInt32x2(0, 0)], 1, spdCounter);
}

void SPD_ResetAtomicCounter()
{
    rw_spd_global_atomic[FfxInt32x2(0, 0)] = 0;
}

#include "vendor/fsr2/ffx_fsr2_compute_luminance_pyramid.h"

[numthreads(256, 1, 1)]
void cs_main(uint3 group_id : SV_GroupID, uint group_index : SV_GroupIndex)
{
    ComputeAutoExposure(group_id, group_index);
}
