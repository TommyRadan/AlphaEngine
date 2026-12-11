// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// FSR 3 frame interpolation's preparation, at the render resolution:
// dilates the frame's motion vectors and depth to each pixel's nearest
// neighbour and reconstructs the previous frame's depth from them. See
// include/fsr3_frame_interpolation.hlsli.

#define FFX_FRAMEINTERPOLATION_BIND_SRV_INPUT_MOTION_VECTORS
#define FFX_FRAMEINTERPOLATION_BIND_SRV_INPUT_DEPTH
#define FFX_FRAMEINTERPOLATION_BIND_UAV_RECONSTRUCTED_DEPTH_PREVIOUS_FRAME
#define FFX_FRAMEINTERPOLATION_BIND_UAV_DILATED_MOTION_VECTORS
#define FFX_FRAMEINTERPOLATION_BIND_UAV_DILATED_DEPTH
#define FFX_FRAMEINTERPOLATION_BIND_CB_FRAMEINTERPOLATION

#include "include/fsr3_frame_interpolation.hlsli"
#include "vendor/fsr3/frameinterpolation/ffx_frameinterpolation_reconstruct_dilated_velocity_and_previous_depth.h"

[numthreads(8, 8, 1)]
void cs_main(int2 id : SV_DispatchThreadID)
{
    ReconstructAndDilate(id);
}
