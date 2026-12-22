// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// The depth convention of a view of the scene, and the maths that reads
// its depth (frame_resources::scene_depth) back. Every constant and
// function matches its C++ twin in rendering_engine/view_depth.hpp. The
// depth is reversed, near 1 and far 0, in a 32-bit float buffer. The stored
// depth is the NDC z itself, so a clip-space reprojection takes it
// unchanged (see the velocity pass).
#ifndef AE_DEPTH_UTILS_HLSLI
#define AE_DEPTH_UTILS_HLSLI

// The depth of a point on the near plane, and on the far plane, which the
// depth is cleared to.
static const float DEPTH_NEAR = 1.0;
static const float DEPTH_FAR = 0.0;

// One over the longest view depth an unprojection gives: a point the
// projection puts at infinity lands that far away.
static const float DEPTH_MIN_W = 1.0e-9;

// Whether no surface was drawn where the depth is `depth`.
bool depth_is_background(float depth)
{
    return depth <= DEPTH_FAR;
}

// Whether depth `a` is nearer the camera than depth `b` by more than
// `margin`, in depth.
bool depth_is_nearer(float a, float b, float margin)
{
    return a > b + margin;
}

// The nearest, and the farthest, of two depths.
float depth_nearest(float a, float b)
{
    return max(a, b);
}

float depth_farthest(float a, float b)
{
    return min(a, b);
}

// The positive view depth, along the camera's forward axis, of `depth`
// through a perspective projection with its planes at near_plane and
// far_plane. The background maps to far_plane, so a fog or fade driven by
// this value covers the sky as well as geometry.
float linearize_depth(float depth, float near_plane, float far_plane)
{
    float w = (depth + (1.0 - depth) * (near_plane / far_plane)) / near_plane;
    return 1.0 / max(w, DEPTH_MIN_W);
}

// The point that projects to `ndc` at `depth`: in view space through the
// inverse of a projection, in the world through the inverse of a
// view-projection.
float3 unproject_point(float4x4 inverseMatrix, float2 ndc, float depth)
{
    float4 position = mul(inverseMatrix, float4(ndc, depth, 1.0));
    return position.xyz / max(position.w, DEPTH_MIN_W);
}

// The direction, not normalised, from the near plane into the view of the
// ray through `ndc`, for a far plane at any distance.
float3 unproject_ray(float4x4 inverseMatrix, float2 ndc)
{
    float4 nearPoint = mul(inverseMatrix, float4(ndc, DEPTH_NEAR, 1.0));
    float4 farPoint = mul(inverseMatrix, float4(ndc, DEPTH_FAR, 1.0));
    return farPoint.xyz * nearPoint.w - nearPoint.xyz * farPoint.w;
}

// The positive view depth of `depth` through the inverse of a perspective
// or an orthographic projection. Only the projection's z and w rows take
// part, which the temporal-AA jitter does not touch.
float unproject_view_depth(float4x4 inverseProjection, float depth)
{
    return -unproject_point(inverseProjection, float2(0.0, 0.0), depth).z;
}

#endif // AE_DEPTH_UTILS_HLSLI
