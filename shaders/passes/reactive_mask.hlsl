// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// The reactive mask pass (rendering_engine::reactive_mask_pass): draws the
// draws whose material is reactive (material::reactive) into an r8
// target at the render resolution, each writing its reactive value, which
// the pipeline blends with max. FSR 2's depth clip kernel reads the result
// as its reactive mask (include/fsr2.hlsli), in FidelityFX's convention: 0
// accumulates as usual, 1 takes the current frame alone.
//
// The vertex stage places a draw from its record in the draw-data buffer
// (group 1) by its current model matrix (and, SKINNED, its joint palette)
// through the jittered view-projection the scene pass rasterised with. The
// pass has no depth attachment: the fragment stage keeps a fragment only
// where it is not behind the surface the scene depth holds, on view-space
// distances with the velocity pass's slack, so a reactive surface hidden
// behind another marks nothing and a transparent one, which writes no
// depth, marks where it is seen. POINTS draws a point draw at a size the
// pass does not know the material's own for, so the fragment stage also
// discards a fragment in front of the scene's surface: a reactive point
// draw marks the pixels its depth is in.

#include "include/bindings.hlsli"
#include "include/per_draw.hlsli"

// The block rendering_engine::reactive_mask_pass uploads per draw (std140,
// 144 bytes).
struct ReactiveDraw
{
    // This frame's view-projection with the jitter applied, as the scene
    // pass rasterised the depth with.
    float4x4 jitteredViewProjection;
    // The inverse of the camera's projection, which turns a depth into a
    // view-space distance.
    float4x4 inverseProjection;
    // x: the relative and y: the absolute slack of the depth comparison,
    // z: the draw's reactive value.
    float4 params;
};

[[vk::binding(0, 0)]] Texture2D sceneDepth;
[[vk::binding(0 + BINDING_SAMPLER_OFFSET, 0)]] SamplerState sceneDepth_sampler;
[[vk::binding(1, 0)]] ConstantBuffer<ReactiveDraw> u_draw;

#ifdef POINTS
// The diameter, in pixels, every point is drawn at: at least as wide as a
// point material draws one.
static const float REACTIVE_POINT_SIZE = 16.0;
#endif

struct vertex_input
{
    [[vk::location(0)]] float3 position : POSITION;
#ifdef SKINNED
    [[vk::location(4)]] uint4 joints : BLENDINDICES;
    [[vk::location(5)]] float4 weights : BLENDWEIGHT;
#endif
    uint instance : SV_InstanceID;
};

struct vertex_output
{
    float4 position : SV_Position;
#ifdef POINTS
    // Last, as in the points material: on Direct3D 12 the point size is an
    // ordinary output, which the fragment stage does not read.
    [[vk::builtin("PointSize")]] float pointSize : PSIZE;
#endif
};

vertex_output vs_main(vertex_input input)
{
    DrawData draw = draw_record(input.instance);
#ifdef SKINNED
    float4 localPosition = mul(skin_matrix(draw, input.joints, input.weights), float4(input.position, 1.0));
#else
    float4 localPosition = float4(input.position, 1.0);
#endif
    vertex_output output;
    output.position = mul(u_draw.jitteredViewProjection, mul(draw.modelMatrix, localPosition));
#ifdef POINTS
    output.pointSize = REACTIVE_POINT_SIZE;
#endif
    return output;
}

float view_depth(float depth)
{
    float4 view = mul(u_draw.inverseProjection, float4(0.0, 0.0, depth, 1.0));
    return -view.z / view.w;
}

float ps_main(vertex_output input) : SV_Target0
{
    float sceneDistance = view_depth(sceneDepth.Load(int3(int2(input.position.xy), 0)).r);
    float fragmentDistance = view_depth(input.position.z);
    float slack = sceneDistance * u_draw.params.x + u_draw.params.y;
    if (fragmentDistance > sceneDistance + slack)
    {
        discard;
    }
#ifdef POINTS
    if (fragmentDistance < sceneDistance - slack)
    {
        discard;
    }
#endif
    return u_draw.params.z;
}
