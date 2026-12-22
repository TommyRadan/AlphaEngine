// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// Ground-truth ambient occlusion, stage 1 of 3
// (rendering_engine::ambient_occlusion_pass): the horizon search at half
// resolution. Texel t stands for full-resolution pixel 2t, whose depth it
// reconstructs a view-space position and a normal from (the normal from the
// depth of the pixel's neighbours, each axis from the side whose depth
// steps less, so an edge does not bend it); then, for each slice, a
// direction across the screen turned by the pixel's noise, it marches the
// depth both ways out to the radius projected at the pixel's depth, keeps
// the highest horizon of each side (an occluder fading out of it toward
// the radius) and integrates the slice's visibility. Writes the visibility
// averaged over the slices, unclamped, and the pixel's view depth, which the temporal
// and upsample stages compare depths with.

#include "include/bindings.hlsli"
#include "include/gtao.hlsli"

[[vk::binding(0, 0)]] ConstantBuffer<AmbientOcclusion> u_params;
[[vk::binding(1, 0)]] Texture2D sceneDepth;
[[vk::binding(2, 0)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> occlusion;

// The longest search, in full-resolution pixels, a slice may take.
static const float MAX_RADIUS_PIXELS = 256.0;

// Where along the radius an occluder starts fading out of the horizon, as
// a fraction of the radius.
static const float FALLOFF_START = 0.4;

// The sine of the angle above a pixel's tangent plane a tap must rise to
// occlude it.
static const float TANGENT_BIAS = 0.05;

float load_depth(int2 pixel, int2 size)
{
    return sceneDepth.Load(int3(clamp(pixel, int2(0, 0), size - 1), 0)).r;
}

float3 position_at(int2 pixel, int2 size)
{
    float2 uv = ((float2)(pixel) + 0.5) / (float2)(size);
    return gtao_view_position(u_params, uv, load_depth(pixel, size));
}

[numthreads(8, 8, 1)]
void cs_main(uint3 dispatch_id : SV_DispatchThreadID)
{
    uint width;
    uint height;
    occlusion.GetDimensions(width, height);
    int2 texel = int2(dispatch_id.xy);
    if (any(texel >= int2(width, height)))
    {
        return;
    }
    sceneDepth.GetDimensions(width, height);
    int2 fullSize = int2(width, height);
    int2 pixel = min(texel * 2, fullSize - 1);

    float depth = load_depth(pixel, fullSize);
    if (depth_is_background(depth))
    {
        occlusion[texel] = float4(1.0, GTAO_FAR, 0.0, 1.0);
        return;
    }
    float3 position = position_at(pixel, fullSize);
    // Toward the eye: along the ray through the pixel for a perspective
    // camera, along the view axis everywhere for an orthographic one.
    bool perspective = u_params.frame.w > 0.5;
    float3 view = perspective ? normalize(-position) : float3(0.0, 0.0, 1.0);

    // The normal from the neighbours' positions, each axis from the side
    // closer in depth.
    float3 left = position_at(pixel - int2(1, 0), fullSize);
    float3 right = position_at(pixel + int2(1, 0), fullSize);
    float3 up = position_at(pixel - int2(0, 1), fullSize);
    float3 down = position_at(pixel + int2(0, 1), fullSize);
    float3 dx = abs(right.z - position.z) < abs(position.z - left.z) ? right - position : position - left;
    float3 dy = abs(down.z - position.z) < abs(position.z - up.z) ? down - position : position - up;
    float3 normal = normalize(cross(dx, dy));
    if (dot(normal, view) < 0.0)
    {
        normal = -normal;
    }

    float radius = u_params.settings.x;
    int slices = max((int)(u_params.settings.z), 1);
    int steps = max((int)(u_params.settings.w), 1);
    float viewDepth = -position.z;
    float radiusPixels = radius * u_params.frame.z / (perspective ? viewDepth : 1.0);
    radiusPixels = min(radiusPixels, MAX_RADIUS_PIXELS);
    if (radiusPixels < 1.0)
    {
        occlusion[texel] = float4(1.0, viewDepth, 0.0, 1.0);
        return;
    }

    // The slices' rotation and the steps' offset, both from the texel's
    // noise, moved along each frame the temporal stage averages over.
    float frameOffset = u_params.frame.x;
    float rotation = gtao_noise((float2)(texel) + 5.588238 * frameOffset);
    float stepOffset = gtao_noise((float2)(texel.yx) + 17.0 + 5.588238 * frameOffset);
    float2 uv = ((float2)(pixel) + 0.5) / (float2)(fullSize);
    float falloffRange = max(radius * (1.0 - FALLOFF_START), 1e-4);

    float visibility = 0.0;
    for (int slice = 0; slice < slices; ++slice)
    {
        float angle = ((float)(slice) + rotation) * (3.14159265 / (float)(slices));
        float2 omega = float2(cos(angle), sin(angle));
        // The slice's direction in view space: toward the point one pixel
        // along omega at the pixel's own depth.
        float3 across = gtao_view_position(u_params, uv + omega / (float2)(fullSize), depth) - position;
        float3 direction = normalize(across);

        float horizons[2] = {-1.0, -1.0};
        for (int side = 0; side < 2; ++side)
        {
            float2 sideOmega = side == 0 ? omega : -omega;
            for (int tapIndex = 0; tapIndex < steps; ++tapIndex)
            {
                float t = ((float)(tapIndex) + stepOffset) / (float)(steps);
                float reach = 1.0 + t * t * (radiusPixels - 1.0);
                int2 tap = pixel + int2(round(sideOmega * reach));
                if (any(tap < int2(0, 0)) || any(tap >= fullSize))
                {
                    break;
                }
                float tapDepth = load_depth(tap, fullSize);
                if (depth_is_background(tapDepth))
                {
                    continue;
                }
                float3 delta = position_at(tap, fullSize) - position;
                float deltaLength = length(delta);
                // A tap at or below the pixel's tangent plane cannot occlude
                // it; the margin keeps the depth's quantisation on a curved
                // or sloped surface from reading as an occluder.
                if (deltaLength <= 1e-5 || dot(delta, normal) <= TANGENT_BIAS * deltaLength)
                {
                    continue;
                }
                float horizonCos = dot(delta / deltaLength, view);
                float weight = saturate((radius - deltaLength) / falloffRange);
                horizons[side] = max(horizons[side], lerp(-1.0, horizonCos, weight));
            }
        }
        visibility += gtao_slice_visibility(normal, view, direction, horizons[0], horizons[1]);
    }
    visibility /= (float)(slices);

    // Unclamped: one pixel's few slices can exceed 1 where the hemisphere
    // is open, and only average to 1 over the rotations and neighbours the
    // temporal and upsample stages gather, so the clamp waits for the
    // upsample.
    occlusion[texel] = float4(visibility, viewDepth, 0.0, 1.0);
}
