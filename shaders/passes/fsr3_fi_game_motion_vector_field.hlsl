// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// FSR 3 frame interpolation: scatters each pixel's motion vector, halved,
// to where it lies in the frame between, the nearest winning.

#define FFX_FRAMEINTERPOLATION_BIND_SRV_DILATED_MOTION_VECTORS
#define FFX_FRAMEINTERPOLATION_BIND_SRV_DILATED_DEPTH
#define FFX_FRAMEINTERPOLATION_BIND_SRV_PREVIOUS_INTERPOLATION_SOURCE
#define FFX_FRAMEINTERPOLATION_BIND_SRV_CURRENT_INTERPOLATION_SOURCE
#define FFX_FRAMEINTERPOLATION_BIND_UAV_GAME_MOTION_VECTOR_FIELD_X
#define FFX_FRAMEINTERPOLATION_BIND_UAV_GAME_MOTION_VECTOR_FIELD_Y
#define FFX_FRAMEINTERPOLATION_BIND_CB_FRAMEINTERPOLATION

#include "include/fsr3_frame_interpolation.hlsli"
#include "vendor/fsr3/frameinterpolation/ffx_frameinterpolation_game_motion_vector_field.h"

[numthreads(8, 8, 1)]
void cs_main(int2 id : SV_DispatchThreadID)
{
    computeGameFieldMvs(id);
}
