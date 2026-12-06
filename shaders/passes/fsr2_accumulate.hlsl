// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// FSR 2's last kernel, at the output resolution: reprojects the history,
// upsamples the current frame onto the output pixels with a Lanczos
// kernel, rectifies the history against it, accumulates the two, updates
// the locks and the luma history, and writes the next history, whose
// colour is the upscaled image. See include/fsr2.hlsli.

#define FSR2_BIND_SRV_INPUT_EXPOSURE
#define FSR2_BIND_SRV_DILATED_REACTIVE_MASKS
#define FSR2_BIND_SRV_DILATED_MOTION_VECTORS
#define FSR2_BIND_SRV_INTERNAL_UPSCALED
#define FSR2_BIND_SRV_LOCK_STATUS
#define FSR2_BIND_SRV_PREPARED_INPUT_COLOR
#define FSR2_BIND_SRV_SCENE_LUMINANCE_MIPS
#define FSR2_BIND_SRV_LUMA_HISTORY
#define FSR2_BIND_UAV_INTERNAL_UPSCALED
#define FSR2_BIND_UAV_LOCK_STATUS
#define FSR2_BIND_UAV_NEW_LOCKS
#define FSR2_BIND_UAV_LUMA_HISTORY

#include "include/fsr2.hlsli"
#include "vendor/fsr2/ffx_fsr2_common.h"
#include "vendor/fsr2/ffx_fsr2_sample.h"
#include "vendor/fsr2/ffx_fsr2_upsample.h"
// FSR 2 shifts an int literal by the luma mip level, which DXC finds
// ambiguous in type; the shift is FidelityFX's, and its result what it means.
#pragma dxc diagnostic push
#pragma dxc diagnostic ignored "-Wambig-lit-shift"
#include "vendor/fsr2/ffx_fsr2_postprocess_lock_status.h"
#pragma dxc diagnostic pop
#include "vendor/fsr2/ffx_fsr2_reproject.h"
#include "vendor/fsr2/ffx_fsr2_accumulate.h"

[numthreads(8, 8, 1)]
void cs_main(uint3 group_id : SV_GroupID, uint3 group_thread_id : SV_GroupThreadID)
{
    // Work group rows count from the bottom up, as in FSR 2's own kernel;
    // each pixel's work is independent of the order.
    const uint group_rows = (uint(DisplaySize().y) + 7) / 8;
    const uint2 group = uint2(group_id.x, group_rows - group_id.y - 1);
    Accumulate(int2(group * uint2(8, 8) + group_thread_id.xy));
}
