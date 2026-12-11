// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// FSR 3 frame interpolation's first kernel each frame, at the render
// resolution: empties the motion vector fields and the disocclusion mask
// and counts the frames since the last reset.

#define FFX_FRAMEINTERPOLATION_BIND_SRV_OPTICAL_FLOW_SCENE_CHANGE_DETECTION
#define FFX_FRAMEINTERPOLATION_BIND_UAV_GAME_MOTION_VECTOR_FIELD_X
#define FFX_FRAMEINTERPOLATION_BIND_UAV_GAME_MOTION_VECTOR_FIELD_Y
#define FFX_FRAMEINTERPOLATION_BIND_UAV_OPTICAL_FLOW_MOTION_VECTOR_FIELD_X
#define FFX_FRAMEINTERPOLATION_BIND_UAV_OPTICAL_FLOW_MOTION_VECTOR_FIELD_Y
#define FFX_FRAMEINTERPOLATION_BIND_UAV_DISOCCLUSION_MASK
#define FFX_FRAMEINTERPOLATION_BIND_UAV_COUNTERS
#define FFX_FRAMEINTERPOLATION_BIND_CB_FRAMEINTERPOLATION

#include "include/fsr3_frame_interpolation.hlsli"
#include "vendor/fsr3/frameinterpolation/ffx_frameinterpolation_setup.h"

[numthreads(8, 8, 1)]
void cs_main(int2 id : SV_DispatchThreadID)
{
    setupFrameinterpolationResources(id);
}
