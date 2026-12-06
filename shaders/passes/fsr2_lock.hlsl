// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// FSR 2's fourth kernel, at the render resolution: marks, at the output
// resolution, the thin features (a texel brighter or darker than every
// neighbour that differs from it) whose history the accumulation locks,
// and resets the reprojected depth for the next frame. See
// include/fsr2.hlsli.

#define FSR2_BIND_SRV_LOCK_INPUT_LUMA
#define FSR2_BIND_UAV_NEW_LOCKS
#define FSR2_BIND_UAV_RECONSTRUCTED_PREV_NEAREST_DEPTH

#include "include/fsr2.hlsli"
#include "vendor/fsr2/ffx_fsr2_common.h"
#include "vendor/fsr2/ffx_fsr2_sample.h"
#include "vendor/fsr2/ffx_fsr2_lock.h"

[numthreads(8, 8, 1)]
void cs_main(uint3 dispatch_id : SV_DispatchThreadID)
{
    ComputeLock(int2(dispatch_id.xy));
}
