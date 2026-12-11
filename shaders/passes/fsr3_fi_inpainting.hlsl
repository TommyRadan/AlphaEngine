// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// FSR 3 frame interpolation's last kernel: fills the pixels neither
// image shows from the inpainting pyramid.

#define FFX_FRAMEINTERPOLATION_BIND_SRV_OPTICAL_FLOW_SCENE_CHANGE_DETECTION
#define FFX_FRAMEINTERPOLATION_BIND_SRV_INPAINTING_PYRAMID
#define FFX_FRAMEINTERPOLATION_BIND_SRV_PRESENT_BACKBUFFER
#define FFX_FRAMEINTERPOLATION_BIND_SRV_CURRENT_INTERPOLATION_SOURCE
#define FFX_FRAMEINTERPOLATION_BIND_UAV_OUTPUT
#define FFX_FRAMEINTERPOLATION_BIND_CB_FRAMEINTERPOLATION

#include "include/fsr3_frame_interpolation.hlsli"
#include "vendor/fsr3/frameinterpolation/ffx_frameinterpolation_inpainting.h"

[numthreads(8, 8, 1)]
void cs_main(int2 id : SV_DispatchThreadID)
{
    computeInpainting(id);
}
