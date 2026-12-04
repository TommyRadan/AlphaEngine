// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// What the ground-truth ambient occlusion kernels share
// (rendering_engine::ambient_occlusion_pass): the parameters block, the
// view-space reconstruction from the scene depth and the closed-form
// visibility of one slice, mirrored by rendering_engine::gtao_slice_visibility
// (rendering_engine/passes/ambient_occlusion.hpp), whose comment has the
// method.
#ifndef AE_GTAO_HLSLI
#define AE_GTAO_HLSLI

#include "include/coordinates.hlsli"

// The pass's std140 parameters block, 160 bytes, written by
// ambient_occlusion_pass::upload_params:
//     0   float4x4 inverseProjection   the projection the scene depth was
//                                      rasterised with (temporal-AA jitter
//                                      included), inverted
//    64   float4x4 reprojection        this frame's view space -> the
//                                      previous frame's unjittered clip space
//   128   float4 settings              x radius, y intensity, z slices,
//                                      w steps per side
//   144   float4 frame                 x noise frame, y 1 while the history
//                                      is valid, z the projection's pixel
//                                      scale (projection[1][1] * height / 2),
//                                      w 1 for a perspective projection
struct AmbientOcclusion
{
    float4x4 inverseProjection;
    float4x4 reprojection;
    float4 settings;
    float4 frame;
};

// The view depth a background pixel (depth 1) is stored at: no surface
// compares equal to it, so nothing reads the occlusion stored there.
static const float GTAO_FAR = 65504.0;

// The view-space position the scene depth @p depth at texture coordinate
// @p uv was rasterised from.
float3 gtao_view_position(AmbientOcclusion params, float2 uv, float depth)
{
    float4 view = mul(params.inverseProjection, float4(uv_to_ndc(uv), depth, 1.0));
    return view.xyz / view.w;
}

// Interleaved gradient noise (Jimenez 2014) at @p pixel: a value in [0, 1)
// that differs from each neighbour, so a pattern of it averages out over a
// small footprint.
float gtao_noise(float2 pixel)
{
    return frac(52.9829189 * frac(dot(pixel, float2(0.06711056, 0.00583715))));
}

// The cosine-weighted visibility of one slice; see the C++ mirror for the
// parameters.
float gtao_slice_visibility(float3 normal,
                            float3 view,
                            float3 direction,
                            float horizonCosPositive,
                            float horizonCosNegative)
{
    const float halfPi = 1.57079632679;
    float3 ortho = direction - view * dot(direction, view);
    float orthoLength = length(ortho);
    if (orthoLength <= 1e-6)
    {
        return 0.0;
    }
    ortho /= orthoLength;
    float3 axis = normalize(cross(ortho, view));
    float3 projected = normal - axis * dot(normal, axis);
    float projectedLength = length(projected);
    if (projectedLength <= 1e-6)
    {
        return 0.0;
    }
    float signN = dot(ortho, projected) >= 0.0 ? 1.0 : -1.0;
    float cosN = clamp(dot(projected, view) / projectedLength, 0.0, 1.0);
    float n = signN * acos(cosN);

    float cosPositive = max(horizonCosPositive, cos(n + halfPi));
    float cosNegative = max(horizonCosNegative, cos(n - halfPi));
    float h0 = -acos(clamp(cosNegative, -1.0, 1.0));
    float h1 = acos(clamp(cosPositive, -1.0, 1.0));
    h0 = n + clamp(h0 - n, -halfPi, halfPi);
    h1 = n + clamp(h1 - n, -halfPi, halfPi);

    float sinN = sin(n);
    float arc0 = (cosN + 2.0 * h0 * sinN - cos(2.0 * h0 - n)) * 0.25;
    float arc1 = (cosN + 2.0 * h1 * sinN - cos(2.0 * h1 - n)) * 0.25;
    return projectedLength * (arc0 + arc1);
}

#endif // AE_GTAO_HLSLI
