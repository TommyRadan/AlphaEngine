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
// The grid's ray-plane intersection and shading are in include/grid.hlsli,
// which the grid pass after the temporal-AA resolve shares; this is the
// grid as the scene pass draws it while temporal AA is off.

#include "include/depth_utils.hlsli"
#include "include/per_frame.hlsli"
#include "include/per_draw.hlsli"
#include "include/grid.hlsli"

struct vertex_input
{
    [[vk::location(0)]] float3 position : POSITION;
};

struct vertex_output
{
    float4 position : SV_Position;
    [[vk::location(0)]] float3 nearPoint : NEAR_POINT;
    [[vk::location(1)]] float3 ray : VIEW_RAY;
    [[vk::location(2)]] float3 cameraPoint : CAMERA_POINT;
};

struct fragment_output
{
    [[vk::location(0)]] float4 color : SV_Target0;
    float depth : SV_Depth;
};

vertex_output vs_main(vertex_input input)
{
    vertex_output output;
    float2 ndc = input.position.xy;
    output.nearPoint = unproject_point(u_frame.inverseViewProjectionMatrix, ndc, DEPTH_NEAR);
    output.ray = unproject_ray(u_frame.inverseViewProjectionMatrix, ndc);
    output.cameraPoint = u_frame.cameraPosition.xyz;

    output.position = float4(ndc, DEPTH_NEAR, 1.0);
    return output;
}

fragment_output ps_main(vertex_output input)
{
    float t = grid_ground_t(input.nearPoint, input.ray);
    float3 world = input.nearPoint + t * input.ray;

    // Reconstructed depth, through the per-draw model matrix
    // (identity for the origin grid). The NDC z is already the [0, 1]
    // window depth. The grid is drawn directly: its pushed index names its
    // record.
    DrawData draw = draw_record_pushed();
    float4 clip = mul(mul(u_frame.viewProjectionMatrix, draw.modelMatrix), float4(world, 1.0));
    fragment_output output;
    output.depth = clip.z / clip.w;
    // Behind the camera or past the far plane there is nothing to draw.
    if (!(t > 0.0 && depth_is_nearer(output.depth, DEPTH_FAR, 0.0)))
    {
        discard;
    }

    float4 shaded = grid_shade(world, input.cameraPoint);
    if (shaded.a <= 0.001)
    {
        discard;
    }
    output.color = shaded;
    return output;
}
