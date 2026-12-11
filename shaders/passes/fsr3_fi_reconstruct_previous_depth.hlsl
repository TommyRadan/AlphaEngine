// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// FSR 3 frame interpolation: the depth of the frame between the previous
// and the current one, each pixel's dilated depth moved half its motion.

#define FFX_FRAMEINTERPOLATION_BIND_SRV_DILATED_MOTION_VECTORS
#define FFX_FRAMEINTERPOLATION_BIND_SRV_DILATED_DEPTH
#define FFX_FRAMEINTERPOLATION_BIND_UAV_RECONSTRUCTED_DEPTH_INTERPOLATED_FRAME
#define FFX_FRAMEINTERPOLATION_BIND_CB_FRAMEINTERPOLATION

#include "include/fsr3_frame_interpolation.hlsli"
#include "vendor/fsr3/frameinterpolation/ffx_frameinterpolation_reconstruct_previous_depth.h"

[numthreads(8, 8, 1)]
void cs_main(int2 id : SV_DispatchThreadID)
{
    reconstructPreviousDepth(id);
}
