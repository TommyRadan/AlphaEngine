// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// FSR 2's second kernel, at the render resolution: dilates the motion
// vectors and depth (each texel takes the motion of the nearest depth
// around it), reprojects the depth into the previous frame, keeping the
// nearest that lands on each texel, and computes the luma the lock kernel
// finds thin features on. See include/fsr2.hlsli.

#define FSR2_BIND_SRV_INPUT_MOTION_VECTORS
#define FSR2_BIND_SRV_INPUT_DEPTH
#define FSR2_BIND_SRV_INPUT_COLOR
#define FSR2_BIND_SRV_INPUT_EXPOSURE
#define FSR2_BIND_UAV_RECONSTRUCTED_PREV_NEAREST_DEPTH
#define FSR2_BIND_UAV_DILATED_MOTION_VECTORS
#define FSR2_BIND_UAV_DILATED_DEPTH
#define FSR2_BIND_UAV_LOCK_INPUT_LUMA

#include "include/fsr2.hlsli"
#include "vendor/fsr2/ffx_fsr2_common.h"
#include "vendor/fsr2/ffx_fsr2_sample.h"
#include "vendor/fsr2/ffx_fsr2_reconstruct_dilated_velocity_and_previous_depth.h"

[numthreads(8, 8, 1)]
void cs_main(uint3 dispatch_id : SV_DispatchThreadID)
{
    ReconstructAndDilate(int2(dispatch_id.xy));
}
