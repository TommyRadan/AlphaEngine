// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// The engine's side of the FSR 2 kernels (shaders/passes/fsr2_*.hlsl).
// The algorithm is AMD FidelityFX Super Resolution 2.2's own shader code,
// its headers kept unchanged under vendor/fsr2/ (served by the shader
// library as vendor/fsr2/<file>); those headers read and write every
// resource through functions the including code defines, which
// FidelityFX's ffx_fsr2_callbacks_hlsl.h does for FidelityFX's own
// runtime and this header does for the engine: the options the headers
// compile with, the constant block, each resource at its engine binding
// and the functions over them.
//
// A kernel defines FSR2_BIND_SRV_<NAME> and FSR2_BIND_UAV_<NAME> for each
// resource it binds, under the names FSR 2's own passes use, before it
// includes this header. Each one declares that resource in group 0 at the
// binding rendering_engine/gpu/shader_bindings.hpp gives it
// (BINDING_FSR2_*): a texture (SRV) with its sampler at
// BINDING_SAMPLER_OFFSET past it, which the functions sample it through,
// a storage image (UAV) with its format. The kernel's own definitions name
// the resources; the binding numbers here are global to the FSR 2 kernels,
// so C++ and HLSL take them from one table.
//
// The engine passes FSR 2 the reactive mask the reactive mask pass draws
// (passes/reactive_mask.hlsl), which a kernel that defines
// FSR2_BIND_SRV_REACTIVE_MASK reads (the depth clip); it passes no
// transparency and composition mask, whose function reads 0, which is what
// FSR 2 reads when an application passes none.

#ifndef FSR2_HLSLI
#define FSR2_HLSLI

#include "include/bindings.hlsli"

// FidelityFX's HLSL path, in 32-bit arithmetic throughout: the engine
// compiles to shader model 6.0, without native 16-bit types.
#define FFX_GPU 1
#define FFX_HLSL 1
#define FFX_HALF 0

// The luminance pyramid reduces through group-shared memory rather than
// wave operations, so FSR 2 asks nothing of a device's subgroup support.
#define SPD_NO_WAVE_OPERATIONS 1

// The engine's inputs: HDR scene colour, motion vectors at the render
// resolution with the jitter already taken out (the velocity pass writes
// unjittered positions), and depth from 0 at the near plane to 1 at the
// far plane.
#define FFX_FSR2_OPTION_HDR_COLOR_INPUT 1
#define FFX_FSR2_OPTION_LOW_RESOLUTION_MOTION_VECTORS 1
#define FFX_FSR2_OPTION_JITTERED_MOTION_VECTORS 0
#define FFX_FSR2_OPTION_INVERTED_DEPTH 0

// No RCAS sharpening: the accumulation writes the upscaled image itself.
#define FFX_FSR2_OPTION_APPLY_SHARPENING 0

// The history is reprojected with the Lanczos kernel computed exactly and
// the current frame upsampled with FSR 2's approximation of it, the
// variants FidelityFX builds wherever it does not use its lookup table, so
// neither kernel reads the table.
#define FFX_FSR2_OPTION_REPROJECT_USE_LANCZOS_TYPE 0
#define FFX_FSR2_OPTION_UPSAMPLE_USE_LANCZOS_TYPE 2
#define FFX_FSR2_OPTION_UPSAMPLE_SAMPLERS_USE_DATA_HALF 0
#define FFX_FSR2_OPTION_REPROJECT_SAMPLERS_USE_DATA_HALF 0
#define FFX_FSR2_OPTION_POSTPROCESSLOCKSTATUS_SAMPLERS_USE_DATA_HALF 0

// FidelityFX's core headers shift literals whose type DXC finds ambiguous;
// the shifts are FidelityFX's, and their results are what it means.
#pragma dxc diagnostic push
#pragma dxc diagnostic ignored "-Wambig-lit-shift"
#include "vendor/fsr2/ffx_common_types.h"
#include "vendor/fsr2/ffx_core_hlsl.h"
#include "vendor/fsr2/ffx_core_gpu_common.h"
#include "vendor/fsr2/ffx_core_portability.h"
#pragma dxc diagnostic pop

// The per-frame constants every kernel reads (std140, 128 bytes), laid out
// as FSR 2's cbFSR2 with one field of the engine's at the end; filled by
// rendering_engine::fsr2_frame_constants (passes/post/fsr2_constants.hpp),
// which mirrors this layout.
struct fsr2_constants
{
    int2 renderSize;
    int2 maxRenderSize;
    int2 displaySize;
    int2 inputColorResourceDimensions;
    int2 lumaMipDimensions;
    int lumaMipLevelToUse;
    int frameIndex;

    float4 deviceToViewDepth;
    float2 jitter;
    float2 motionVectorScale;
    float2 downscaleFactor;
    float2 motionVectorJitterCancellation;
    float preExposure;
    float previousFramePreExposure;
    float tanHalfFov;
    float jitterSequenceLength;
    float deltaTime;
    float dynamicResChangeFactor;
    float viewSpaceToMetersFactor;

    // 1 when the input exposure is the engine's eye adaptation (g: log2 of
    // the exposure), 0 when it is FSR 2's own auto exposure (r: the
    // exposure).
    uint engineExposure;
};

[[vk::binding(BINDING_FSR2_CONSTANTS, 0)]] ConstantBuffer<fsr2_constants> u_fsr2;

FfxInt32x2 RenderSize()
{
    return u_fsr2.renderSize;
}

FfxInt32x2 MaxRenderSize()
{
    return u_fsr2.maxRenderSize;
}

FfxInt32x2 DisplaySize()
{
    return u_fsr2.displaySize;
}

FfxInt32x2 InputColorResourceDimensions()
{
    return u_fsr2.inputColorResourceDimensions;
}

FfxInt32x2 LumaMipDimensions()
{
    return u_fsr2.lumaMipDimensions;
}

FfxInt32 LumaMipLevelToUse()
{
    return u_fsr2.lumaMipLevelToUse;
}

FfxInt32 FrameIndex()
{
    return u_fsr2.frameIndex;
}

FfxFloat32x2 Jitter()
{
    return u_fsr2.jitter;
}

FfxFloat32x4 DeviceToViewSpaceTransformFactors()
{
    return u_fsr2.deviceToViewDepth;
}

FfxFloat32x2 MotionVectorScale()
{
    return u_fsr2.motionVectorScale;
}

FfxFloat32x2 DownscaleFactor()
{
    return u_fsr2.downscaleFactor;
}

FfxFloat32x2 MotionVectorJitterCancellation()
{
    return u_fsr2.motionVectorJitterCancellation;
}

FfxFloat32 PreExposure()
{
    return u_fsr2.preExposure;
}

FfxFloat32 PreviousFramePreExposure()
{
    return u_fsr2.previousFramePreExposure;
}

FfxFloat32 TanHalfFoV()
{
    return u_fsr2.tanHalfFov;
}

FfxFloat32 JitterSequenceLength()
{
    return u_fsr2.jitterSequenceLength;
}

FfxFloat32 DeltaTime()
{
    return u_fsr2.deltaTime;
}

FfxFloat32 DynamicResChangeFactor()
{
    return u_fsr2.dynamicResChangeFactor;
}

FfxFloat32 ViewSpaceToMetersFactor()
{
    return u_fsr2.viewSpaceToMetersFactor;
}

// A texture FSR 2 reads, with the sampler it samples it through (the
// texture's own: linear with clamped edges for those FSR 2 filters).
#define FSR2_TEXTURE(TYPE, NAME, SLOT)                                                                             \
    [[vk::binding(SLOT, 0)]] Texture2D<TYPE> NAME;                                                                   \
    [[vk::binding(SLOT + BINDING_SAMPLER_OFFSET, 0)]] SamplerState NAME##_sampler

// A storage image FSR 2 writes, and reads back where its functions do.
#define FSR2_STORAGE(FORMAT, TYPE, NAME, SLOT)                                                                     \
    [[vk::binding(SLOT, 0)]] [[vk::image_format(FORMAT)]] RWTexture2D<TYPE> NAME

// A storage image the luminance pyramid's work groups share within one
// dispatch: its last group reads what the others wrote.
#define FSR2_COHERENT_STORAGE(FORMAT, TYPE, NAME, SLOT)                                                            \
    [[vk::binding(SLOT, 0)]] [[vk::image_format(FORMAT)]] globallycoherent RWTexture2D<TYPE> NAME

#if defined(FSR2_BIND_SRV_INPUT_COLOR)
FSR2_TEXTURE(FfxFloat32x4, r_input_color_jittered, BINDING_FSR2_INPUT_COLOR);
#endif
#if defined(FSR2_BIND_SRV_INPUT_DEPTH)
FSR2_TEXTURE(FfxFloat32, r_input_depth, BINDING_FSR2_INPUT_DEPTH);
#endif
#if defined(FSR2_BIND_SRV_INPUT_MOTION_VECTORS)
FSR2_TEXTURE(FfxFloat32x2, r_input_motion_vectors, BINDING_FSR2_INPUT_MOTION_VECTORS);
#endif
#if defined(FSR2_BIND_SRV_INPUT_EXPOSURE)
FSR2_TEXTURE(FfxFloat32x2, r_input_exposure, BINDING_FSR2_INPUT_EXPOSURE);
#endif
#if defined(FSR2_BIND_SRV_RECONSTRUCTED_PREV_NEAREST_DEPTH)
FSR2_TEXTURE(FfxUInt32, r_reconstructed_previous_nearest_depth, BINDING_FSR2_RECONSTRUCTED_PREVIOUS_DEPTH);
#endif
#if defined(FSR2_BIND_SRV_DILATED_MOTION_VECTORS)
FSR2_TEXTURE(FfxFloat32x2, r_dilated_motion_vectors, BINDING_FSR2_DILATED_MOTION_VECTORS);
#endif
#if defined(FSR2_BIND_SRV_PREVIOUS_DILATED_MOTION_VECTORS)
FSR2_TEXTURE(FfxFloat32x2, r_previous_dilated_motion_vectors, BINDING_FSR2_PREVIOUS_DILATED_MOTION_VECTORS);
#endif
#if defined(FSR2_BIND_SRV_DILATED_DEPTH)
FSR2_TEXTURE(FfxFloat32, r_dilatedDepth, BINDING_FSR2_DILATED_DEPTH);
#endif
#if defined(FSR2_BIND_SRV_LOCK_INPUT_LUMA)
FSR2_TEXTURE(FfxFloat32, r_lock_input_luma, BINDING_FSR2_LOCK_INPUT_LUMA);
#endif
#if defined(FSR2_BIND_SRV_REACTIVE_MASK)
FSR2_TEXTURE(FfxFloat32, r_reactive_mask, BINDING_FSR2_INPUT_REACTIVE_MASK);
#endif
#if defined(FSR2_BIND_SRV_DILATED_REACTIVE_MASKS)
FSR2_TEXTURE(FfxFloat32x2, r_dilated_reactive_masks, BINDING_FSR2_DILATED_REACTIVE_MASKS);
#endif
#if defined(FSR2_BIND_SRV_PREPARED_INPUT_COLOR)
FSR2_TEXTURE(FfxFloat32x4, r_prepared_input_color, BINDING_FSR2_PREPARED_INPUT_COLOR);
#endif
#if defined(FSR2_BIND_SRV_SCENE_LUMINANCE_MIPS)
FSR2_TEXTURE(FfxFloat32, r_imgMips, BINDING_FSR2_SCENE_LUMINANCE);
#endif
#if defined(FSR2_BIND_SRV_INTERNAL_UPSCALED)
FSR2_TEXTURE(FfxFloat32x4, r_internal_upscaled_color, BINDING_FSR2_INTERNAL_UPSCALED);
#endif
#if defined(FSR2_BIND_SRV_LOCK_STATUS)
FSR2_TEXTURE(FfxFloat32x2, r_lock_status, BINDING_FSR2_LOCK_STATUS);
#endif
#if defined(FSR2_BIND_SRV_LUMA_HISTORY)
FSR2_TEXTURE(FfxFloat32x4, r_luma_history, BINDING_FSR2_LUMA_HISTORY);
#endif

#if defined(FSR2_BIND_UAV_RECONSTRUCTED_PREV_NEAREST_DEPTH)
FSR2_STORAGE("r32ui", FfxUInt32, rw_reconstructed_previous_nearest_depth, BINDING_FSR2_RW_RECONSTRUCTED_PREVIOUS_DEPTH);
#endif
#if defined(FSR2_BIND_UAV_DILATED_MOTION_VECTORS)
FSR2_STORAGE("rg16f", FfxFloat32x2, rw_dilated_motion_vectors, BINDING_FSR2_RW_DILATED_MOTION_VECTORS);
#endif
#if defined(FSR2_BIND_UAV_DILATED_DEPTH)
FSR2_STORAGE("r32f", FfxFloat32, rw_dilatedDepth, BINDING_FSR2_RW_DILATED_DEPTH);
#endif
#if defined(FSR2_BIND_UAV_LOCK_INPUT_LUMA)
FSR2_STORAGE("r16f", FfxFloat32, rw_lock_input_luma, BINDING_FSR2_RW_LOCK_INPUT_LUMA);
#endif
#if defined(FSR2_BIND_UAV_DILATED_REACTIVE_MASKS)
FSR2_STORAGE("rg8", FfxFloat32x2, rw_dilated_reactive_masks, BINDING_FSR2_RW_DILATED_REACTIVE_MASKS);
#endif
#if defined(FSR2_BIND_UAV_PREPARED_INPUT_COLOR)
FSR2_STORAGE("rgba16f", FfxFloat32x4, rw_prepared_input_color, BINDING_FSR2_RW_PREPARED_INPUT_COLOR);
#endif
#if defined(FSR2_BIND_UAV_NEW_LOCKS)
FSR2_STORAGE("r8", FfxFloat32, rw_new_locks, BINDING_FSR2_RW_NEW_LOCKS);
#endif
#if defined(FSR2_BIND_UAV_INTERNAL_UPSCALED)
FSR2_STORAGE("rgba16f", FfxFloat32x4, rw_internal_upscaled_color, BINDING_FSR2_RW_INTERNAL_UPSCALED);
#endif
#if defined(FSR2_BIND_UAV_LOCK_STATUS)
FSR2_STORAGE("rg16f", FfxFloat32x2, rw_lock_status, BINDING_FSR2_RW_LOCK_STATUS);
#endif
#if defined(FSR2_BIND_UAV_LUMA_HISTORY)
FSR2_STORAGE("rgba8", FfxFloat32x4, rw_luma_history, BINDING_FSR2_RW_LUMA_HISTORY);
#endif
#if defined(FSR2_BIND_UAV_SPD_GLOBAL_ATOMIC)
FSR2_COHERENT_STORAGE("r32ui", FfxUInt32, rw_spd_global_atomic, BINDING_FSR2_RW_SPD_ATOMIC);
#endif
#if defined(FSR2_BIND_UAV_EXPOSURE_MIP_LUMA_CHANGE)
FSR2_COHERENT_STORAGE("r16f", FfxFloat32, rw_img_mip_shading_change, BINDING_FSR2_RW_LUMINANCE_SHADING_CHANGE);
#endif
#if defined(FSR2_BIND_UAV_EXPOSURE_MIP_5)
FSR2_COHERENT_STORAGE("r16f", FfxFloat32, rw_img_mip_5, BINDING_FSR2_RW_LUMINANCE_MIP_5);
#endif
#if defined(FSR2_BIND_UAV_AUTO_EXPOSURE)
FSR2_STORAGE("rg32f", FfxFloat32x2, rw_auto_exposure, BINDING_FSR2_RW_AUTO_EXPOSURE);
#endif

// The functions FSR 2's headers read and write through, as
// ffx_fsr2_callbacks_hlsl.h defines them, each sampling through its
// texture's own sampler.

#if defined(FSR2_BIND_SRV_SCENE_LUMINANCE_MIPS)
FfxFloat32 LoadMipLuma(FfxUInt32x2 iPxPos, FfxUInt32 mipLevel)
{
    return r_imgMips.mips[mipLevel][iPxPos];
}

FfxFloat32 SampleMipLuma(FfxFloat32x2 fUV, FfxUInt32 mipLevel)
{
    return r_imgMips.SampleLevel(r_imgMips_sampler, fUV, mipLevel);
}
#endif

#if defined(FSR2_BIND_SRV_INPUT_DEPTH)
FfxFloat32 LoadInputDepth(FfxUInt32x2 iPxPos)
{
    return r_input_depth[iPxPos];
}
#endif

// The reactive mask, in FidelityFX's convention: 0 accumulates as usual, 1
// takes the current frame alone (see the file comment).
#if defined(FSR2_BIND_SRV_REACTIVE_MASK)
FfxFloat32 LoadReactiveMask(FfxUInt32x2 iPxPos)
{
    return r_reactive_mask[iPxPos];
}
#else
FfxFloat32 LoadReactiveMask(FfxUInt32x2 iPxPos)
{
    return 0.0f;
}
#endif

// No transparency and composition mask (see the file comment).

FfxFloat32 LoadTransparencyAndCompositionMask(FfxUInt32x2 iPxPos)
{
    return 0.0f;
}

#if defined(FSR2_BIND_SRV_INPUT_COLOR)
FfxFloat32x3 LoadInputColor(FfxUInt32x2 iPxPos)
{
    return r_input_color_jittered[iPxPos].rgb;
}

FfxFloat32x3 SampleInputColor(FfxFloat32x2 fUV)
{
    return r_input_color_jittered.SampleLevel(r_input_color_jittered_sampler, fUV, 0).rgb;
}
#endif

#if defined(FSR2_BIND_SRV_PREPARED_INPUT_COLOR)
FfxFloat32x3 LoadPreparedInputColor(FfxUInt32x2 iPxPos)
{
    return r_prepared_input_color[iPxPos].xyz;
}

FfxFloat32 SampleDepthClip(FfxFloat32x2 fUV)
{
    return r_prepared_input_color.SampleLevel(r_prepared_input_color_sampler, fUV, 0).w;
}
#endif

#if defined(FSR2_BIND_SRV_INPUT_MOTION_VECTORS)
FfxFloat32x2 LoadInputMotionVector(FfxUInt32x2 iPxDilatedMotionVectorPos)
{
    return r_input_motion_vectors[iPxDilatedMotionVectorPos].xy * MotionVectorScale();
}
#endif

#if defined(FSR2_BIND_SRV_INTERNAL_UPSCALED)
FfxFloat32x4 LoadHistory(FfxUInt32x2 iPxHistory)
{
    return r_internal_upscaled_color[iPxHistory];
}
#endif

#if defined(FSR2_BIND_UAV_LUMA_HISTORY)
void StoreLumaHistory(FfxUInt32x2 iPxPos, FfxFloat32x4 fLumaHistory)
{
    rw_luma_history[iPxPos] = fLumaHistory;
}
#endif

#if defined(FSR2_BIND_SRV_LUMA_HISTORY)
FfxFloat32x4 SampleLumaHistory(FfxFloat32x2 fUV)
{
    return r_luma_history.SampleLevel(r_luma_history_sampler, fUV, 0);
}
#endif

#if defined(FSR2_BIND_UAV_INTERNAL_UPSCALED)
void StoreInternalColorAndWeight(FfxUInt32x2 iPxPos, FfxFloat32x4 fColorAndWeight)
{
    rw_internal_upscaled_color[iPxPos] = fColorAndWeight;
}
#endif

// The accumulation writes the upscaled image as the history's colour too,
// so it is not stored twice: the pass after the kernels reads it from the
// history (rw_internal_upscaled_color's rgb).
void StoreUpscaledOutput(FfxUInt32x2 iPxPos, FfxFloat32x3 fColor)
{
}

#if defined(FSR2_BIND_SRV_LOCK_STATUS)
FfxFloat32x2 LoadLockStatus(FfxUInt32x2 iPxPos)
{
    return r_lock_status[iPxPos];
}

FfxFloat32x2 SampleLockStatus(FfxFloat32x2 fUV)
{
    return r_lock_status.SampleLevel(r_lock_status_sampler, fUV, 0);
}
#endif

#if defined(FSR2_BIND_UAV_LOCK_STATUS)
void StoreLockStatus(FfxUInt32x2 iPxPos, FfxFloat32x2 fLockStatus)
{
    rw_lock_status[iPxPos] = fLockStatus;
}
#endif

#if defined(FSR2_BIND_SRV_LOCK_INPUT_LUMA)
FfxFloat32 LoadLockInputLuma(FfxUInt32x2 iPxPos)
{
    return r_lock_input_luma[iPxPos];
}
#endif

#if defined(FSR2_BIND_UAV_LOCK_INPUT_LUMA)
void StoreLockInputLuma(FfxUInt32x2 iPxPos, FfxFloat32 fLuma)
{
    rw_lock_input_luma[iPxPos] = fLuma;
}
#endif

#if defined(FSR2_BIND_UAV_NEW_LOCKS)
FfxFloat32 LoadRwNewLocks(FfxUInt32x2 iPxPos)
{
    return rw_new_locks[iPxPos];
}

void StoreNewLocks(FfxUInt32x2 iPxPos, FfxFloat32 newLock)
{
    rw_new_locks[iPxPos] = newLock;
}
#endif

#if defined(FSR2_BIND_UAV_PREPARED_INPUT_COLOR)
void StorePreparedInputColor(FFX_PARAMETER_IN FfxUInt32x2 iPxPos, FFX_PARAMETER_IN FfxFloat32x4 fTonemapped)
{
    rw_prepared_input_color[iPxPos] = fTonemapped;
}
#endif

#if defined(FSR2_BIND_SRV_RECONSTRUCTED_PREV_NEAREST_DEPTH)
FfxFloat32 LoadReconstructedPrevDepth(FfxUInt32x2 iPxPos)
{
    return asfloat(r_reconstructed_previous_nearest_depth[iPxPos]);
}
#endif

#if defined(FSR2_BIND_UAV_RECONSTRUCTED_PREV_NEAREST_DEPTH)
// The nearest of the depths reprojected onto a texel: depth grows away
// from the camera, and a non-negative float orders as its bits do.
void StoreReconstructedDepth(FfxUInt32x2 iPxSample, FfxFloat32 fDepth)
{
    InterlockedMin(rw_reconstructed_previous_nearest_depth[iPxSample], asuint(fDepth));
}

void SetReconstructedDepth(FfxUInt32x2 iPxSample, const FfxUInt32 uValue)
{
    rw_reconstructed_previous_nearest_depth[iPxSample] = uValue;
}
#endif

#if defined(FSR2_BIND_UAV_DILATED_DEPTH)
void StoreDilatedDepth(FFX_PARAMETER_IN FfxUInt32x2 iPxPos, FFX_PARAMETER_IN FfxFloat32 fDepth)
{
    rw_dilatedDepth[iPxPos] = fDepth;
}
#endif

#if defined(FSR2_BIND_UAV_DILATED_MOTION_VECTORS)
void StoreDilatedMotionVector(FFX_PARAMETER_IN FfxUInt32x2 iPxPos, FFX_PARAMETER_IN FfxFloat32x2 fMotionVector)
{
    rw_dilated_motion_vectors[iPxPos] = fMotionVector;
}
#endif

#if defined(FSR2_BIND_SRV_DILATED_MOTION_VECTORS)
FfxFloat32x2 LoadDilatedMotionVector(FfxUInt32x2 iPxInput)
{
    return r_dilated_motion_vectors[iPxInput].xy;
}
#endif

#if defined(FSR2_BIND_SRV_PREVIOUS_DILATED_MOTION_VECTORS)
FfxFloat32x2 SamplePreviousDilatedMotionVector(FfxFloat32x2 uv)
{
    return r_previous_dilated_motion_vectors.SampleLevel(r_previous_dilated_motion_vectors_sampler, uv, 0).xy;
}
#endif

#if defined(FSR2_BIND_SRV_DILATED_DEPTH)
FfxFloat32 LoadDilatedDepth(FfxUInt32x2 iPxInput)
{
    return r_dilatedDepth[iPxInput];
}
#endif

#if defined(FSR2_BIND_SRV_INPUT_EXPOSURE)
// The exposure FSR 2 maps the colour by before it compares and blends,
// as the tonemap will: the engine's eye adaptation (exp2 of its g), or
// FSR 2's own auto exposure (its r); 1 where it reads 0, before either
// has metered a frame.
FfxFloat32 Exposure()
{
    const FfxFloat32x2 value = r_input_exposure[FfxUInt32x2(0, 0)];
    FfxFloat32 exposure = u_fsr2.engineExposure != 0 ? exp2(value.y) : value.x;
    if (exposure == 0.0f)
    {
        exposure = 1.0f;
    }
    return exposure;
}
#endif

// FSR 2's Lanczos lookup table is not bound: neither option above reads it.
FfxFloat32 SampleLanczos2Weight(FfxFloat32 x)
{
    return 0.0f;
}

#if defined(FSR2_BIND_SRV_DILATED_REACTIVE_MASKS)
FfxFloat32x2 SampleDilatedReactiveMasks(FfxFloat32x2 fUV)
{
    return r_dilated_reactive_masks.SampleLevel(r_dilated_reactive_masks_sampler, fUV, 0);
}
#endif

#if defined(FSR2_BIND_UAV_DILATED_REACTIVE_MASKS)
void StoreDilatedReactiveMasks(FFX_PARAMETER_IN FfxUInt32x2 iPxPos, FFX_PARAMETER_IN FfxFloat32x2 fDilatedReactiveMasks)
{
    rw_dilated_reactive_masks[iPxPos] = fDilatedReactiveMasks;
}
#endif

#endif // FSR2_HLSLI
