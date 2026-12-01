// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// The velocity pass's per-frame block (set 0, binding 1), shared by its
// camera reprojection (passes/velocity.frag.glsl) and its object pipelines
// (passes/object_velocity.{vert,frag}.glsl); laid out by
// rendering_engine::velocity_pass (std140, 352 bytes).
#ifndef AE_REPROJECTION_GLSL
#define AE_REPROJECTION_GLSL

layout(set = 0, binding = 1, std140) uniform Reprojection
{
    // previousViewProjection * inverse(viewProjection), both unjittered.
    mat4 reprojection;
    // xy: this frame's projection jitter in NDC.
    vec4 jitter;
    // This frame's view-projection with the jitter applied, as the scene
    // pass rasterised the depth with.
    mat4 jitteredViewProjection;
    // This frame's and the previous frame's unjittered view-projections.
    mat4 viewProjection;
    mat4 previousViewProjection;
    // The inverse of the camera's projection, which turns a depth into a
    // view-space distance.
    mat4 inverseProjection;
    // x: the relative and y: the absolute slack of the object depth
    // comparison (motion_vectors.hpp).
    vec4 depthTolerance;
} u_reproj;

#endif // AE_REPROJECTION_GLSL
