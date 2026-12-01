// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// Analytic infinite grid. The vertex positions arrive already in clip
// space (xy in {-1, 3}, a fullscreen triangle), so the vertex stage only
// has to unproject the near / far plane points back into world space for
// the fragment ray-march. The fragment stage intersects the per-pixel view
// ray with the z = 0 ground plane, draws two grid scales plus the X/Y world
// axes with derivative-based anti-aliasing, fades with distance, and
// writes the reconstructed depth so the scene occludes the grid.
//
// GRID_FADE_DISTANCE is the world-space radius from the camera past which
// the grid has fully faded to nothing; grid_material injects it as a
// define, the default below only keeps the file compiling on its own.

#include "include/per_frame.hlsli"
#include "include/per_draw.hlsli"

#ifndef GRID_FADE_DISTANCE
#define GRID_FADE_DISTANCE 100.0
#endif

struct vertex_input
{
    [[vk::location(0)]] float3 position : POSITION;
};

struct vertex_output
{
    float4 position : SV_Position;
    [[vk::location(0)]] float3 nearPoint : NEAR_POINT;
    [[vk::location(1)]] float3 farPoint : FAR_POINT;
    [[vk::location(2)]] float3 cameraPoint : CAMERA_POINT;
};

struct fragment_output
{
    [[vk::location(0)]] float4 color : SV_Target0;
    float depth : SV_Depth;
};

float3 unproject(float2 ndc, float z, float4x4 inverseViewProj)
{
    float4 world = mul(inverseViewProj, float4(ndc, z, 1.0));
    return world.xyz / world.w;
}

vertex_output vs_main(vertex_input input)
{
    vertex_output output;
    float2 ndc = input.position.xy;
    // NDC depth: near plane at z = 0, far at z = 1.
    output.nearPoint = unproject(ndc, 0.0, u_frame.inverseViewProjectionMatrix);
    output.farPoint = unproject(ndc, 1.0, u_frame.inverseViewProjectionMatrix);
    output.cameraPoint = u_frame.cameraPosition.xyz;

    output.position = float4(ndc, 0.0, 1.0);
    return output;
}

// Coverage of the nearest grid line at the given spacing, with
// screen-space-derivative anti-aliasing. 1.0 on a line, 0.0 in a
// cell.
float gridCoverage(float2 p, float spacing)
{
    float2 coord = p / spacing;
    float2 derivative = fwidth(coord);
    float2 lineDistance = abs(frac(coord - 0.5) - 0.5) / max(derivative, (float2)1e-8);
    float closest = min(lineDistance.x, lineDistance.y);
    return 1.0 - min(closest, 1.0);
}

fragment_output ps_main(vertex_output input)
{
    float3 rayDirection = input.farPoint - input.nearPoint;

    // Intersect the ray with the Z-up ground plane (z = 0). t
    // outside (0, 1) means the plane is behind the camera or past
    // the far plane, so there is nothing to draw.
    float t = -input.nearPoint.z / rayDirection.z;
    if (t <= 0.0 || t >= 1.0)
    {
        discard;
    }

    float3 world = input.nearPoint + t * rayDirection;

    // Reconstructed depth, through the per-draw model matrix
    // (identity for the origin grid). The NDC z is already the [0, 1]
    // window depth. The grid is drawn directly: its pushed index names its
    // record.
    DrawData draw = draw_record_pushed();
    float4 clip = mul(mul(u_frame.viewProjectionMatrix, draw.modelMatrix), float4(world, 1.0));
    fragment_output output;
    output.depth = clip.z / clip.w;

    float2 plane = world.xy;
    float minor = gridCoverage(plane, 1.0);
    float major = gridCoverage(plane, 10.0);

    float3 minorColor = (float3)0.32;
    float3 majorColor = (float3)0.55;
    float3 color = lerp(minorColor, majorColor, major);
    float alpha = max(minor * 0.55, major);

    // Coloured world axes: the Y axis (x = 0) green, the X axis
    // (y = 0) red, each one derivative-width wide.
    float2 axisWidth = fwidth(plane);
    if (abs(world.x) < axisWidth.x)
    {
        color = float3(0.25, 0.85, 0.35);
        alpha = max(alpha, 1.0);
    }
    if (abs(world.y) < axisWidth.y)
    {
        color = float3(0.9, 0.3, 0.35);
        alpha = max(alpha, 1.0);
    }

    // Fade out with distance from the camera so the grid dissolves
    // into the horizon rather than aliasing into a solid mass.
    float fade = 1.0 - clamp(length(world - input.cameraPoint) / GRID_FADE_DISTANCE, 0.0, 1.0);
    alpha *= fade * fade;

    if (alpha <= 0.001)
    {
        discard;
    }
    output.color = float4(color, alpha);
    return output;
}
