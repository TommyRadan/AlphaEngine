// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// FSR 3 frame interpolation: where the frame between sees what the
// previous or the current frame does not.

#define FFX_FRAMEINTERPOLATION_BIND_SRV_GAME_MOTION_VECTOR_FIELD_X
#define FFX_FRAMEINTERPOLATION_BIND_SRV_GAME_MOTION_VECTOR_FIELD_Y
#define FFX_FRAMEINTERPOLATION_BIND_SRV_RECONSTRUCTED_DEPTH_PREVIOUS_FRAME
#define FFX_FRAMEINTERPOLATION_BIND_SRV_DILATED_DEPTH
#define FFX_FRAMEINTERPOLATION_BIND_SRV_RECONSTRUCTED_DEPTH_INTERPOLATED_FRAME
#define FFX_FRAMEINTERPOLATION_BIND_SRV_INPAINTING_PYRAMID
#define FFX_FRAMEINTERPOLATION_BIND_UAV_DISOCCLUSION_MASK
#define FFX_FRAMEINTERPOLATION_BIND_CB_FRAMEINTERPOLATION

#include "include/fsr3_frame_interpolation.hlsli"
#include "vendor/fsr3/frameinterpolation/ffx_frameinterpolation_disocclusion_mask.h"

[numthreads(8, 8, 1)]
void cs_main(int2 id : SV_DispatchThreadID)
{
    computeDisocclusionMask(id);
}
