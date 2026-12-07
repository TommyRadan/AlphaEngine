// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// FSR 2's third kernel, at the render resolution: compares the depth with
// the previous frame's reprojected into this one to find what the history
// cannot hold (disocclusion), dilates the reactive masks, and writes the
// colour prepared for the accumulation with that depth clip beside it.
// See include/fsr2.hlsli.

#define FSR2_BIND_SRV_RECONSTRUCTED_PREV_NEAREST_DEPTH
#define FSR2_BIND_SRV_DILATED_MOTION_VECTORS
#define FSR2_BIND_SRV_DILATED_DEPTH
#define FSR2_BIND_SRV_PREVIOUS_DILATED_MOTION_VECTORS
#define FSR2_BIND_SRV_INPUT_MOTION_VECTORS
#define FSR2_BIND_SRV_INPUT_COLOR
#define FSR2_BIND_SRV_INPUT_DEPTH
#define FSR2_BIND_SRV_INPUT_EXPOSURE
#define FSR2_BIND_SRV_REACTIVE_MASK
#define FSR2_BIND_UAV_DILATED_REACTIVE_MASKS
#define FSR2_BIND_UAV_PREPARED_INPUT_COLOR

#include "include/fsr2.hlsli"
#include "vendor/fsr2/ffx_fsr2_common.h"
#include "vendor/fsr2/ffx_fsr2_sample.h"
#include "vendor/fsr2/ffx_fsr2_depth_clip.h"

[numthreads(8, 8, 1)]
void cs_main(uint3 dispatch_id : SV_DispatchThreadID)
{
    DepthClip(int2(dispatch_id.xy));
}
