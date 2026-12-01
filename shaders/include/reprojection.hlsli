// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// The velocity pass's per-frame block (set 0, binding 1), shared by its
// camera reprojection (passes/velocity.hlsl) and its object pipelines
// (passes/object_velocity.hlsl); laid out by
// rendering_engine::velocity_pass (std140, 352 bytes).
#ifndef AE_REPROJECTION_HLSLI
#define AE_REPROJECTION_HLSLI

struct Reprojection
{
    // previousViewProjection * inverse(viewProjection), both unjittered.
    float4x4 reprojection;
    // xy: this frame's projection jitter in NDC.
    float4 jitter;
    // This frame's view-projection with the jitter applied, as the scene
    // pass rasterised the depth with.
    float4x4 jitteredViewProjection;
    // This frame's and the previous frame's unjittered view-projections.
    float4x4 viewProjection;
    float4x4 previousViewProjection;
    // The inverse of the camera's projection, which turns a depth into a
    // view-space distance.
    float4x4 inverseProjection;
    // x: the relative and y: the absolute slack of the object depth
    // comparison (motion_vectors.hpp).
    float4 depthTolerance;
};

[[vk::binding(1, 0)]] ConstantBuffer<Reprojection> u_reproj;

#endif // AE_REPROJECTION_HLSLI
