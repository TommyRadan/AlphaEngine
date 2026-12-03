// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// The editor's analytic ground grid, shared by the two ways it is drawn:
// the grid material in the scene pass (materials/grid.hlsl), and the grid
// pass after the temporal-AA resolve (passes/editor_grid.hlsl). Both cast
// a view ray per pixel from the near and far plane points, intersect it
// with the Z-up ground plane (z = 0) and shade the point the same way:
// two grid scales plus the X / Y world axes with derivative-based
// anti-aliasing, faded with distance.
//
// GRID_FADE_DISTANCE is the world-space radius from the camera past which
// the grid has fully faded to nothing; the drawing code injects it as a
// define, the default below only keeps the file compiling on its own.

#ifndef AE_GRID_HLSLI
#define AE_GRID_HLSLI

#ifndef GRID_FADE_DISTANCE
#define GRID_FADE_DISTANCE 100.0
#endif

// The world point `ndc` (z the NDC depth: 0 the near plane, 1 the far)
// unprojects to through `inverseViewProj`.
float3 grid_unproject(float2 ndc, float z, float4x4 inverseViewProj)
{
    float4 world = mul(inverseViewProj, float4(ndc, z, 1.0));
    return world.xyz / world.w;
}

// Where the view ray from `nearPoint` to `farPoint` crosses the ground
// plane, as the fraction `t` of the way along it; outside (0, 1) the plane
// is behind the camera or past the far plane.
float grid_ground_t(float3 nearPoint, float3 farPoint)
{
    return -nearPoint.z / (farPoint.z - nearPoint.z);
}

// Coverage of the nearest grid line at the given spacing, with
// screen-space-derivative anti-aliasing. 1.0 on a line, 0.0 in a
// cell.
float grid_coverage(float2 p, float spacing)
{
    float2 coord = p / spacing;
    float2 derivative = fwidth(coord);
    float2 lineDistance = abs(frac(coord - 0.5) - 0.5) / max(derivative, (float2)1e-8);
    float closest = min(lineDistance.x, lineDistance.y);
    return 1.0 - min(closest, 1.0);
}

// The grid's colour (rgb) and coverage (a) at the ground-plane point
// `world`, seen from `cameraPoint`.
float4 grid_shade(float3 world, float3 cameraPoint)
{
    float2 plane = world.xy;
    float minor = grid_coverage(plane, 1.0);
    float major = grid_coverage(plane, 10.0);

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
    float fade = 1.0 - clamp(length(world - cameraPoint) / GRID_FADE_DISTANCE, 0.0, 1.0);
    alpha *= fade * fade;
    return float4(color, alpha);
}

#endif // AE_GRID_HLSLI
