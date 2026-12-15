// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// The engine's side of the FSR 3 frame interpolation kernels
// (shaders/passes/fsr3_fi_*.hlsl). The algorithm is AMD FidelityFX SDK
// 1.1.4's own shader code, its headers kept unchanged under vendor/fsr3/
// in the SDK's layout (served by the shader library as vendor/fsr3/<file>,
// and found by the paths they include one another by through the
// compiler's include root vendor/fsr3); those headers read and write every
// resource through functions the including code defines, which
// FidelityFX's ffx_frameinterpolation_callbacks_hlsl.h does for
// FidelityFX's own runtime and this header does for the engine: the
// options the headers compile with, the constant blocks, each resource at
// its engine binding and the functions over them.
//
// A kernel defines FFX_FRAMEINTERPOLATION_BIND_SRV_<NAME>,
// FFX_FRAMEINTERPOLATION_BIND_UAV_<NAME> and
// FFX_FRAMEINTERPOLATION_BIND_CB_<NAME> for each resource it binds, under
// the names FidelityFX's own passes use (the value is not read), before it
// includes this header. Each one declares that resource in group 0 at the
// binding rendering_engine/gpu/shader_bindings.hpp gives it
// (BINDING_FSR3_FI_*): a texture (SRV) with its sampler at
// BINDING_SAMPLER_OFFSET past it, which the functions sample it through,
// a storage image (UAV) with its format.
//
// What the engine does not hand FidelityFX's frame interpolation reads as
// FidelityFX reads it when an application hands none: no distortion field
// (FidelityFX's default, one texel of no offset), no HUD-less image (the
// present back buffer is the current image), and no optical flow, so the
// optical flow motion vector field holds no vector and no scene change is
// detected; the interpolation then follows the game's motion vectors.

#ifndef FSR3_FRAME_INTERPOLATION_HLSLI
#define FSR3_FRAME_INTERPOLATION_HLSLI

#include "include/bindings.hlsli"

// FidelityFX's HLSL path, in 32-bit arithmetic throughout: the engine
// compiles to shader model 6.0, without native 16-bit types.
#define FFX_GPU 1
#define FFX_HLSL 1
#define FFX_HALF 0

// The inpainting pyramids reduce through group-shared memory rather than
// wave operations, so the kernels ask nothing of a device's subgroups.
#define FFX_SPD_NO_WAVE_OPERATIONS 1

// The engine's depth runs from 0 at the near plane to 1 at the far plane,
// and its motion vectors are at the render resolution with the jitter
// already taken out (the velocity pass writes unjittered positions).
#define FFX_FRAMEINTERPOLATION_OPTION_INVERTED_DEPTH 0
#define FFX_FRAMEINTERPOLATION_OPTION_JITTERED_MOTION_VECTORS 0
#define FFX_FRAMEINTERPOLATION_OPTION_LOW_RES_MOTION_VECTORS 1

// FidelityFX's core, which includes its parts (ffx_core_hlsl.h and the
// rest) beside it.
#include "vendor/fsr3/ffx_core.h"
#include "vendor/fsr3/frameinterpolation/ffx_frameinterpolation_resources.h"

#define COUNTER_SPD 0
#define COUNTER_FRAME_INDEX_SINCE_LAST_RESET 1

// The per-frame constants every kernel reads (std140, 176 bytes), laid out
// as FidelityFX's cbFI; filled by rendering_engine::fsr3_fi_frame_constants
// (passes/post/fsr3_frame_interpolation_constants.hpp), which mirrors this
// layout.
struct fsr3_fi_constants
{
    int2 renderSize;
    int2 displaySize;

    float2 displaySizeRcp;
    float cameraNear;
    float cameraFar;

    int2 upscalerTargetSize;
    int Mode;
    int reset;

    float4 fDeviceToViewDepth;

    float deltaTime;
    int HUDLessAttachedFactor;
    int2 distortionFieldSize;

    float2 opticalFlowScale;
    int opticalFlowBlockSize;
    uint dispatchFlags;

    int2 maxRenderSize;
    int opticalFlowHalfResMode;
    int NumInstances;

    int2 interpolationRectBase;
    int2 interpolationRectSize;

    float3 debugBarColor;
    uint backBufferTransferFunction;

    float2 minMaxLuminance;
    float fTanHalfFOV;
    int _pad1;

    float2 fJitter;
    float2 fMotionVectorScale;
};

#if defined(FFX_FRAMEINTERPOLATION_BIND_CB_FRAMEINTERPOLATION)
[[vk::binding(BINDING_FSR3_FI_CONSTANTS, 0)]] ConstantBuffer<fsr3_fi_constants> u_fsr3_fi;

FfxFloat32x2 Jitter()
{
    return u_fsr3_fi.fJitter;
}

FfxFloat32x2 MotionVectorScale()
{
    return u_fsr3_fi.fMotionVectorScale;
}

FfxInt32x2 InterpolationRectBase()
{
    return u_fsr3_fi.interpolationRectBase;
}

FfxInt32x2 InterpolationRectSize()
{
    return u_fsr3_fi.interpolationRectSize;
}

FfxInt32x2 RenderSize()
{
    return u_fsr3_fi.renderSize;
}

FfxInt32x2 DisplaySize()
{
    return u_fsr3_fi.displaySize;
}

FfxBoolean Reset()
{
    return u_fsr3_fi.reset == 1;
}

FfxFloat32x4 DeviceToViewSpaceTransformFactors()
{
    return u_fsr3_fi.fDeviceToViewDepth;
}

FfxFloat32x2 GetOpticalFlowScale()
{
    return u_fsr3_fi.opticalFlowScale;
}

FfxInt32 GetOpticalFlowBlockSize()
{
    return u_fsr3_fi.opticalFlowBlockSize;
}

FfxInt32x2 GetOpticalFlowSize()
{
    FfxInt32x2 iOpticalFlowSize = (1.0f / u_fsr3_fi.opticalFlowScale) / FfxFloat32x2(u_fsr3_fi.opticalFlowBlockSize.xx);
    return iOpticalFlowSize;
}

FfxInt32x2 GetOpticalFlowSize2()
{
    return GetOpticalFlowSize() * 1;
}

FfxInt32 GetHUDLessAttachedFactor()
{
    return u_fsr3_fi.HUDLessAttachedFactor;
}

FfxInt32x2 GetDistortionFieldSize()
{
    return u_fsr3_fi.distortionFieldSize;
}

FfxUInt32 GetDispatchFlags()
{
    return u_fsr3_fi.dispatchFlags;
}

FfxInt32x2 GetMaxRenderSize()
{
    return u_fsr3_fi.maxRenderSize;
}

FfxInt32 GetOpticalFlowHalfResMode()
{
    return u_fsr3_fi.opticalFlowHalfResMode;
}

FfxFloat32x3 GetDebugBarColor()
{
    return u_fsr3_fi.debugBarColor;
}

FfxFloat32 TanHalfFoV()
{
    return u_fsr3_fi.fTanHalfFOV;
}

FfxUInt32 BackBufferTransferFunction()
{
    return u_fsr3_fi.backBufferTransferFunction;
}

FfxFloat32 MinLuminance()
{
    return u_fsr3_fi.minMaxLuminance[0];
}

FfxFloat32 MaxLuminance()
{
    return u_fsr3_fi.minMaxLuminance[1];
}
#endif

// The inpainting pyramids' constants (std140, 16 bytes), FidelityFX's
// cbInpaintingPyramid: filled by rendering_engine::fsr3_fi_pyramid_setup.
struct fsr3_fi_pyramid_constants
{
    uint mips;
    uint numWorkGroups;
    uint2 workGroupOffset;
};

#if defined(FFX_FRAMEINTERPOLATION_BIND_CB_INPAINTING_PYRAMID)
[[vk::binding(BINDING_FSR3_FI_PYRAMID_CONSTANTS, 0)]] ConstantBuffer<fsr3_fi_pyramid_constants> u_fsr3_fi_pyramid;

FfxUInt32 NumMips()
{
    return u_fsr3_fi_pyramid.mips;
}

FfxUInt32 NumWorkGroups()
{
    return u_fsr3_fi_pyramid.numWorkGroups;
}

FfxUInt32x2 WorkGroupOffset()
{
    return u_fsr3_fi_pyramid.workGroupOffset;
}
#endif

// A texture the kernels read, with the sampler they sample it through (the
// texture's own: linear with clamped edges for those they filter).
#define FSR3_FI_TEXTURE(TYPE, NAME, SLOT)                                                                          \
    [[vk::binding(SLOT, 0)]] Texture2D<TYPE> NAME;                                                                   \
    [[vk::binding(SLOT + BINDING_SAMPLER_OFFSET, 0)]] SamplerState NAME##_sampler

// A storage image the kernels write, and read back where their functions do.
#define FSR3_FI_STORAGE(FORMAT, TYPE, NAME, SLOT)                                                                  \
    [[vk::binding(SLOT, 0)]] [[vk::image_format(FORMAT)]] RWTexture2D<TYPE> NAME

// A level of the inpainting pyramid: its last level read back within the
// dispatch that writes them all, by the work group that finishes last.
#define FSR3_FI_PYRAMID_LEVEL(INDEX)                                                                               \
    [[vk::binding(BINDING_FSR3_FI_RW_INPAINTING_PYRAMID + INDEX, 0)]] [[vk::image_format("rgba16f")]] RWTexture2D< \
        FfxFloat32x4>                                                                                              \
        rw_inpainting_pyramid##INDEX

// -- What the engine does not hand FidelityFX -------------------------------

// No distortion field: every pixel samples where it is.
FfxFloat32x2 SampleDistortionField(FfxFloat32x2 fUv)
{
    return FfxFloat32x2(0.0, 0.0);
}

// No optical flow: no scene change is ever detected.
FfxUInt32 LoadOpticalFlowSceneChangeDetection(FfxInt32x2 iPxPos)
{
    return 0;
}

FfxBoolean HasSceneChanged()
{
    return false;
}

// No optical flow: its motion vector field holds no vector, which reads
// as no motion with no priority, and writes to it are dropped.
#if defined(FFX_FRAMEINTERPOLATION_BIND_SRV_OPTICAL_FLOW_MOTION_VECTOR_FIELD_X) &&                               \
    defined(FFX_FRAMEINTERPOLATION_BIND_SRV_OPTICAL_FLOW_MOTION_VECTOR_FIELD_Y)
FfxUInt32x2 LoadOpticalFlowFieldMv(FfxInt32x2 iPxSample)
{
    return FfxUInt32x2(0, 0);
}
#endif

#if defined(FFX_FRAMEINTERPOLATION_BIND_UAV_OPTICAL_FLOW_MOTION_VECTOR_FIELD_X) &&                               \
    defined(FFX_FRAMEINTERPOLATION_BIND_UAV_OPTICAL_FLOW_MOTION_VECTOR_FIELD_Y)
FfxUInt32 RWLoadOpticalflowMotionVectorFieldX(FfxInt32x2 iPxPos)
{
    return 0;
}

void StoreOpticalflowMotionVectorFieldX(FfxInt32x2 iPxPos, FfxUInt32 val)
{
}

FfxUInt32 RWLoadOpticalflowMotionVectorFieldY(FfxInt32x2 iPxPos)
{
    return 0;
}

void StoreOpticalflowMotionVectorFieldY(FfxInt32x2 iPxPos, FfxUInt32 val)
{
}

void UpdateOpticalflowMotionVectorField(FfxInt32x2 iPxPos, FfxUInt32x2 packedVector)
{
}
#endif

// -- Textures ---------------------------------------------------------------

#if defined(FFX_FRAMEINTERPOLATION_BIND_SRV_PREVIOUS_INTERPOLATION_SOURCE)
FSR3_FI_TEXTURE(FfxFloat32x4, r_previous_interpolation_source, BINDING_FSR3_FI_PREVIOUS_SOURCE);

FfxFloat32x3 LoadPreviousBackbuffer(FfxInt32x2 iPxPos)
{
    return r_previous_interpolation_source[iPxPos].rgb;
}

FfxFloat32x3 SamplePreviousBackbuffer(FfxFloat32x2 fUv)
{
    return r_previous_interpolation_source.SampleLevel(r_previous_interpolation_source_sampler, fUv, 0).xyz;
}
#endif

#if defined(FFX_FRAMEINTERPOLATION_BIND_SRV_CURRENT_INTERPOLATION_SOURCE)
FSR3_FI_TEXTURE(FfxFloat32x4, r_current_interpolation_source, BINDING_FSR3_FI_CURRENT_SOURCE);

FfxFloat32x3 LoadCurrentBackbuffer(FfxInt32x2 iPxPos)
{
    return r_current_interpolation_source[iPxPos].rgb;
}

FfxFloat32x3 SampleCurrentBackbuffer(FfxFloat32x2 fUv)
{
    return r_current_interpolation_source.SampleLevel(r_current_interpolation_source_sampler, fUv, 0).xyz;
}

// No HUD-less image: the back buffer presented is the current image.
FfxFloat32x4 LoadPresentBackbuffer(FfxInt32x2 iPxInput)
{
    return r_current_interpolation_source[iPxInput];
}

FfxFloat32x4 SamplePresentBackbuffer(FfxFloat32x2 fUv)
{
    return r_current_interpolation_source.SampleLevel(r_current_interpolation_source_sampler, fUv, 0);
}
#endif

#if defined(FFX_FRAMEINTERPOLATION_BIND_SRV_DILATED_MOTION_VECTORS)
FSR3_FI_TEXTURE(FfxFloat32x2, r_dilated_motion_vectors, BINDING_FSR3_FI_DILATED_MOTION_VECTORS);

FfxFloat32x2 LoadDilatedMotionVector(FfxInt32x2 iPxPos)
{
    return r_dilated_motion_vectors[iPxPos].xy;
}
#endif

#if defined(FFX_FRAMEINTERPOLATION_BIND_SRV_DILATED_DEPTH)
FSR3_FI_TEXTURE(FfxFloat32, r_dilated_depth, BINDING_FSR3_FI_DILATED_DEPTH);

FfxFloat32 LoadDilatedDepth(FfxInt32x2 iPxPos)
{
    return r_dilated_depth[iPxPos].x;
}
#endif

#if defined(FFX_FRAMEINTERPOLATION_BIND_SRV_RECONSTRUCTED_DEPTH_PREVIOUS_FRAME)
FSR3_FI_TEXTURE(FfxUInt32, r_reconstructed_depth_previous_frame, BINDING_FSR3_FI_RECONSTRUCTED_PREVIOUS_DEPTH);

FfxFloat32 LoadReconstructedDepthPreviousFrame(FfxInt32x2 iPxInput)
{
    return asfloat(r_reconstructed_depth_previous_frame[iPxInput]);
}
#endif

#if defined(FFX_FRAMEINTERPOLATION_BIND_SRV_RECONSTRUCTED_DEPTH_INTERPOLATED_FRAME)
FSR3_FI_TEXTURE(FfxUInt32,
                r_reconstructed_depth_interpolated_frame,
                BINDING_FSR3_FI_RECONSTRUCTED_INTERPOLATED_DEPTH);

FfxFloat32 LoadEstimatedInterpolationFrameDepth(FfxInt32x2 iPxInput)
{
    return asfloat(r_reconstructed_depth_interpolated_frame[iPxInput]);
}
#endif

#if defined(FFX_FRAMEINTERPOLATION_BIND_SRV_DISOCCLUSION_MASK)
FSR3_FI_TEXTURE(FfxFloat32x2, r_disocclusion_mask, BINDING_FSR3_FI_DISOCCLUSION_MASK);

FfxFloat32x4 LoadDisocclusionMask(FfxInt32x2 iPxPos)
{
    return FfxFloat32x4(r_disocclusion_mask[iPxPos], 0.0, 0.0);
}

FfxFloat32x4 SampleDisocclusionMask(FfxFloat32x2 fUv)
{
    return FfxFloat32x4(r_disocclusion_mask.SampleLevel(r_disocclusion_mask_sampler, fUv, 0), 0.0, 0.0);
}
#endif

#if defined(FFX_FRAMEINTERPOLATION_BIND_SRV_GAME_MOTION_VECTOR_FIELD_X) &&                                       \
    defined(FFX_FRAMEINTERPOLATION_BIND_SRV_GAME_MOTION_VECTOR_FIELD_Y)
FSR3_FI_TEXTURE(FfxUInt32, r_game_motion_vector_field_x, BINDING_FSR3_FI_GAME_FIELD_X);
FSR3_FI_TEXTURE(FfxUInt32, r_game_motion_vector_field_y, BINDING_FSR3_FI_GAME_FIELD_Y);

FfxUInt32x2 LoadGameFieldMv(FfxInt32x2 iPxSample)
{
    return FfxUInt32x2(r_game_motion_vector_field_x[iPxSample], r_game_motion_vector_field_y[iPxSample]);
}
#endif

#if defined(FFX_FRAMEINTERPOLATION_BIND_SRV_OUTPUT)
FSR3_FI_TEXTURE(FfxFloat32x4, r_output, BINDING_FSR3_FI_OUTPUT);

FfxFloat32x4 LoadFrameInterpolationOutput(FfxInt32x2 iPxInput)
{
    return r_output[iPxInput];
}
#endif

#if defined(FFX_FRAMEINTERPOLATION_BIND_SRV_INPAINTING_PYRAMID)
FSR3_FI_TEXTURE(FfxFloat32x4, r_inpainting_pyramid, BINDING_FSR3_FI_INPAINTING_PYRAMID);

FfxFloat32x4 LoadInpaintingPyramid(FfxInt32 mipLevel, FfxUInt32x2 iPxInput)
{
    return r_inpainting_pyramid.mips[mipLevel][iPxInput];
}
#endif

#if defined(FFX_FRAMEINTERPOLATION_BIND_SRV_COUNTERS)
[[vk::binding(BINDING_FSR3_FI_COUNTERS, 0)]] StructuredBuffer<FfxUInt32> r_counters;

FfxUInt32 LoadCounter(FfxInt32 iPxPos)
{
    return r_counters[iPxPos];
}

FfxUInt32 FrameIndexSinceLastReset()
{
    return LoadCounter(COUNTER_FRAME_INDEX_SINCE_LAST_RESET);
}
#endif

#if defined(FFX_FRAMEINTERPOLATION_BIND_SRV_INPUT_DEPTH)
FSR3_FI_TEXTURE(FfxFloat32, r_input_depth, BINDING_FSR3_FI_INPUT_DEPTH);

FfxFloat32 LoadInputDepth(FfxInt32x2 iPxPos)
{
    return r_input_depth[iPxPos];
}
#endif

#if defined(FFX_FRAMEINTERPOLATION_BIND_SRV_INPUT_MOTION_VECTORS)
FSR3_FI_TEXTURE(FfxFloat32x2, r_input_motion_vectors, BINDING_FSR3_FI_INPUT_MOTION_VECTORS);

FfxFloat32x2 LoadInputMotionVector(FfxInt32x2 iPxDilatedMotionVectorPos)
{
    return r_input_motion_vectors[iPxDilatedMotionVectorPos].xy * MotionVectorScale();
}
#endif

// -- Storage images ---------------------------------------------------------

#if defined(FFX_FRAMEINTERPOLATION_BIND_UAV_OUTPUT)
FSR3_FI_STORAGE("rgba16f", FfxFloat32x4, rw_output, BINDING_FSR3_FI_RW_OUTPUT);

FfxFloat32x4 RWLoadFrameinterpolationOutput(FfxInt32x2 iPxPos)
{
    return rw_output[iPxPos];
}

void StoreFrameinterpolationOutput(FfxInt32x2 iPxPos, FfxFloat32x4 val)
{
    rw_output[iPxPos] = val;
}
#endif

#if defined(FFX_FRAMEINTERPOLATION_BIND_UAV_DILATED_MOTION_VECTORS)
FSR3_FI_STORAGE("rg16f", FfxFloat32x2, rw_dilated_motion_vectors, BINDING_FSR3_FI_RW_DILATED_MOTION_VECTORS);

FfxFloat32x2 RWLoadDilatedMotionVectors(FfxInt32x2 iPxPos)
{
    return rw_dilated_motion_vectors[iPxPos];
}

void StoreDilatedMotionVectors(FfxInt32x2 iPxPos, FfxFloat32x2 val)
{
    rw_dilated_motion_vectors[iPxPos] = val;
}
#endif

#if defined(FFX_FRAMEINTERPOLATION_BIND_UAV_DILATED_DEPTH)
FSR3_FI_STORAGE("r32f", FfxFloat32, rw_dilated_depth, BINDING_FSR3_FI_RW_DILATED_DEPTH);

FfxFloat32 RWLoadDilatedDepth(FfxInt32x2 iPxPos)
{
    return rw_dilated_depth[iPxPos];
}

void StoreDilatedDepth(FfxInt32x2 iPxPos, FfxFloat32 val)
{
    rw_dilated_depth[iPxPos] = val;
}
#endif

#if defined(FFX_FRAMEINTERPOLATION_BIND_UAV_RECONSTRUCTED_DEPTH_PREVIOUS_FRAME)
FSR3_FI_STORAGE("r32ui",
                FfxUInt32,
                rw_reconstructed_depth_previous_frame,
                BINDING_FSR3_FI_RW_RECONSTRUCTED_PREVIOUS_DEPTH);

FfxFloat32 RWLoadReconstructedDepthPreviousFrame(FfxInt32x2 iPxPos)
{
    return ffxAsFloat(rw_reconstructed_depth_previous_frame[iPxPos]);
}

// The nearest depth landing in a texel: an atomic minimum of the depths'
// bits, which order as the depths do for depths of one sign.
void UpdateReconstructedDepthPreviousFrame(FfxInt32x2 iPxSample, FfxFloat32 fDepth)
{
    InterlockedMin(rw_reconstructed_depth_previous_frame[iPxSample], ffxAsUInt32(fDepth));
}
#endif

#if defined(FFX_FRAMEINTERPOLATION_BIND_UAV_RECONSTRUCTED_DEPTH_INTERPOLATED_FRAME)
FSR3_FI_STORAGE("r32ui",
                FfxUInt32,
                rw_reconstructed_depth_interpolated_frame,
                BINDING_FSR3_FI_RW_RECONSTRUCTED_INTERPOLATED_DEPTH);

FfxFloat32 RWLoadReconstructedDepthInterpolatedFrame(FfxInt32x2 iPxPos)
{
    return ffxAsFloat(rw_reconstructed_depth_interpolated_frame[iPxPos]);
}

void StoreReconstructedDepthInterpolatedFrame(FfxInt32x2 iPxPos, FfxFloat32 value)
{
    rw_reconstructed_depth_interpolated_frame[iPxPos] = ffxAsUInt32(value);
}

void UpdateReconstructedDepthInterpolatedFrame(FfxInt32x2 iPxSample, FfxFloat32 fDepth)
{
    InterlockedMin(rw_reconstructed_depth_interpolated_frame[iPxSample], ffxAsUInt32(fDepth));
}
#endif

#if defined(FFX_FRAMEINTERPOLATION_BIND_UAV_DISOCCLUSION_MASK)
FSR3_FI_STORAGE("rg8", FfxFloat32x2, rw_disocclusion_mask, BINDING_FSR3_FI_RW_DISOCCLUSION_MASK);

FfxFloat32x2 RWLoadDisocclusionMask(FfxInt32x2 iPxPos)
{
    return rw_disocclusion_mask[iPxPos];
}

void StoreDisocclusionMask(FfxInt32x2 iPxPos, FfxFloat32x2 val)
{
    rw_disocclusion_mask[iPxPos] = val;
}
#endif

#if defined(FFX_FRAMEINTERPOLATION_BIND_UAV_GAME_MOTION_VECTOR_FIELD_X) &&                                       \
    defined(FFX_FRAMEINTERPOLATION_BIND_UAV_GAME_MOTION_VECTOR_FIELD_Y)
FSR3_FI_STORAGE("r32ui", FfxUInt32, rw_game_motion_vector_field_x, BINDING_FSR3_FI_RW_GAME_FIELD_X);
FSR3_FI_STORAGE("r32ui", FfxUInt32, rw_game_motion_vector_field_y, BINDING_FSR3_FI_RW_GAME_FIELD_Y);

FfxUInt32 RWLoadGameMotionVectorFieldX(FfxInt32x2 iPxPos)
{
    return rw_game_motion_vector_field_x[iPxPos];
}

void StoreGameMotionVectorFieldX(FfxInt32x2 iPxPos, FfxUInt32 val)
{
    rw_game_motion_vector_field_x[iPxPos] = val;
}

FfxUInt32 RWLoadGameMotionVectorFieldY(FfxInt32x2 iPxPos)
{
    return rw_game_motion_vector_field_y[iPxPos];
}

void StoreGameMotionVectorFieldY(FfxInt32x2 iPxPos, FfxUInt32 val)
{
    rw_game_motion_vector_field_y[iPxPos] = val;
}

void UpdateGameMotionVectorField(FfxInt32x2 iPxPos, FfxUInt32x2 packedVector)
{
    InterlockedMax(rw_game_motion_vector_field_x[iPxPos], packedVector.x);
    InterlockedMax(rw_game_motion_vector_field_y[iPxPos], packedVector.y);
}

FfxUInt32 UpdateGameMotionVectorFieldEx(FfxInt32x2 iPxPos, FfxUInt32x2 packedVector)
{
    FfxUInt32 uPreviousValueX = 0;
    FfxUInt32 uPreviousValueY = 0;
    InterlockedMax(rw_game_motion_vector_field_x[iPxPos], packedVector.x, uPreviousValueX);
    InterlockedMax(rw_game_motion_vector_field_y[iPxPos], packedVector.y, uPreviousValueY);
    return ffxMax(uPreviousValueX, uPreviousValueY);
}
#endif

#if defined(FFX_FRAMEINTERPOLATION_BIND_UAV_COUNTERS)
[[vk::binding(BINDING_FSR3_FI_RW_COUNTERS, 0)]] globallycoherent RWStructuredBuffer<FfxUInt32> rw_counters;

FfxUInt32 RWLoadCounter(FfxInt32 iPxPos)
{
    return rw_counters[iPxPos];
}

void StoreCounter(FfxInt32 iPxPos, FfxUInt32 counter)
{
    rw_counters[iPxPos] = counter;
}

void AtomicIncreaseCounter(FfxInt32 iPxPos, out FfxUInt32 oldVal)
{
    InterlockedAdd(rw_counters[iPxPos], 1, oldVal);
}
#endif

#if defined(FFX_FRAMEINTERPOLATION_BIND_UAV_INPAINTING_PYRAMID_MIPMAP_0)
FSR3_FI_PYRAMID_LEVEL(0);
FSR3_FI_PYRAMID_LEVEL(1);
FSR3_FI_PYRAMID_LEVEL(2);
FSR3_FI_PYRAMID_LEVEL(3);
FSR3_FI_PYRAMID_LEVEL(4);
[[vk::binding(BINDING_FSR3_FI_RW_INPAINTING_PYRAMID + 5, 0)]] [[vk::image_format(
    "rgba16f")]] globallycoherent RWTexture2D<FfxFloat32x4> rw_inpainting_pyramid5;
FSR3_FI_PYRAMID_LEVEL(6);
FSR3_FI_PYRAMID_LEVEL(7);
FSR3_FI_PYRAMID_LEVEL(8);
FSR3_FI_PYRAMID_LEVEL(9);
FSR3_FI_PYRAMID_LEVEL(10);
FSR3_FI_PYRAMID_LEVEL(11);
FSR3_FI_PYRAMID_LEVEL(12);

FfxFloat32x4 RWLoadInpaintingPyramid(FfxInt32x2 iPxPos, FfxUInt32 index)
{
#define FSR3_FI_LOAD(idx)                                                                                          \
    if (index == idx)                                                                                              \
    {                                                                                                              \
        return rw_inpainting_pyramid##idx[iPxPos];                                                                 \
    }
    FSR3_FI_LOAD(0);
    FSR3_FI_LOAD(1);
    FSR3_FI_LOAD(2);
    FSR3_FI_LOAD(3);
    FSR3_FI_LOAD(4);
    FSR3_FI_LOAD(5);
    FSR3_FI_LOAD(6);
    FSR3_FI_LOAD(7);
    FSR3_FI_LOAD(8);
    FSR3_FI_LOAD(9);
    FSR3_FI_LOAD(10);
    FSR3_FI_LOAD(11);
    FSR3_FI_LOAD(12);
#undef FSR3_FI_LOAD
    return 0;
}

void StoreInpaintingPyramid(FfxInt32x2 iPxPos, FfxFloat32x4 outValue, FfxUInt32 index)
{
#define FSR3_FI_STORE(idx)                                                                                         \
    if (index == idx)                                                                                              \
    {                                                                                                              \
        rw_inpainting_pyramid##idx[iPxPos] = outValue;                                                             \
    }
    FSR3_FI_STORE(0);
    FSR3_FI_STORE(1);
    FSR3_FI_STORE(2);
    FSR3_FI_STORE(3);
    FSR3_FI_STORE(4);
    FSR3_FI_STORE(5);
    FSR3_FI_STORE(6);
    FSR3_FI_STORE(7);
    FSR3_FI_STORE(8);
    FSR3_FI_STORE(9);
    FSR3_FI_STORE(10);
    FSR3_FI_STORE(11);
    FSR3_FI_STORE(12);
#undef FSR3_FI_STORE
}
#endif

// FidelityFX's ffxLinearFromSrgb picks its branch with ffxZeroOneIsSigned,
// a product with a literal negative infinity (FFX_NEGATIVE_INFINITY_FLOAT),
// which Tint's SPIR-V reader cannot take as a constant, so no WGSL of a
// kernel that decodes sRGB would build. The frame interpolation headers'
// one call of it (RawRGBToLinear) reaches this twin instead: the same
// curve, its branch picked by a comparison, which picks the same side for
// every value but a negative one past the linear segment, where FidelityFX's
// blend of both sides gives NaN and this the linear segment.
FfxFloat32x3 ae_fsr3_linear_from_srgb(FfxFloat32x3 value)
{
    return select(value < 0.04045, value * (1.0 / 12.92), pow(value * (1.0 / 1.055) + (0.055 / 1.055), 2.4));
}
#define ffxLinearFromSrgb ae_fsr3_linear_from_srgb
#include "vendor/fsr3/frameinterpolation/ffx_frameinterpolation_common.h"
#undef ffxLinearFromSrgb

#endif // FSR3_FRAME_INTERPOLATION_HLSLI
