// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// The velocity pass's object pipelines. The vertex stage places a draw
// that moved since the previous frame twice from its record in the
// draw-data buffer (group 1): by its current model matrix (and, SKINNED,
// its current joint palette) and by its previous ones. The jittered
// current position rasterises the draw where the scene pass did; the two
// unjittered clip positions go to the fragment stage, which turns them
// into the motion vector.
//
// The fragment stage writes the motion of a moved draw's surface where
// that surface is what the scene depth holds, over the camera motion the
// pass wrote first (velocity.hlsl). The pass has no depth attachment, so
// the test is made here, on view-space distances with a small slack: the
// object pipelines' vertex stage is not the material's and need not place
// a vertex at bit-identical depth. A fragment behind the scene's surface
// is discarded and the pixel keeps the motion of whatever covers it.
// With POINTS the stages draw a point draw: the vertex stage sets the point
// size, and the fragment stage also discards a fragment in front of the
// scene's surface. rendering_engine::clip_motion, object_fragment_visible
// and object_point_fragment_visible (passes/motion_vectors.hpp) are the
// same computation in C++.

#include "include/bindings.hlsli"
#include "include/coordinates.hlsli"
#include "include/per_draw.hlsli"
#include "include/reprojection.hlsli"

// The leading position of every mesh record, and for SKINNED the joint
// indices and weights of the skinned record, at the locations the standard
// material's skinning variant reads them.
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
    [[vk::location(0)]] float4 currentClip : CURRENT_CLIP;
    [[vk::location(1)]] float4 previousClip : PREVIOUS_CLIP;
#ifdef POINTS
    // Last, as in the points material: on Direct3D 12 the point size is an
    // ordinary output, which the fragment stage does not read.
    [[vk::builtin("PointSize")]] float pointSize : PSIZE;
#endif
};

#ifdef POINTS
// The diameter, in pixels, every point is drawn at: the pass does not know
// a point material's own size, so it covers at least as much as any point
// draws and the fragment stage keeps only the pixels the point's depth is
// in (the other pixels it overlaps hold another surface's depth).
static const float OBJECT_VELOCITY_POINT_SIZE = 16.0;
#endif

[[vk::binding(0, 0)]] Texture2D sceneDepth;
[[vk::binding(0 + BINDING_SAMPLER_OFFSET, 0)]] SamplerState sceneDepth_sampler;

vertex_output vs_main(vertex_input input)
{
    DrawData draw = draw_record(input.instance);
#ifdef SKINNED
    float4 localPosition = mul(skin_matrix(draw, input.joints, input.weights), float4(input.position, 1.0));
    float4 previousLocalPosition =
        mul(previous_skin_matrix(draw, input.joints, input.weights), float4(input.position, 1.0));
#else
    float4 localPosition = float4(input.position, 1.0);
    float4 previousLocalPosition = localPosition;
#endif
    float4 world = mul(draw.modelMatrix, localPosition);
    float4 previousWorld = mul(draw.previousModelMatrix, previousLocalPosition);

    vertex_output output;
    output.currentClip = mul(u_reproj.viewProjection, world);
    output.previousClip = mul(u_reproj.previousViewProjection, previousWorld);
    output.position = mul(u_reproj.jitteredViewProjection, world);
#ifdef POINTS
    output.pointSize = OBJECT_VELOCITY_POINT_SIZE;
#endif
    return output;
}

float view_depth(float depth)
{
    float4 view = mul(u_reproj.inverseProjection, float4(0.0, 0.0, depth, 1.0));
    return -view.z / view.w;
}

float2 ps_main(vertex_output input) : SV_Target0
{
    float sceneDepthValue = sceneDepth.Load(int3(int2(input.position.xy), 0)).r;
    float sceneDistance = view_depth(sceneDepthValue);
    float fragmentDistance = view_depth(input.position.z);
    float slack = sceneDistance * u_reproj.depthTolerance.x + u_reproj.depthTolerance.y;
    if (fragmentDistance > sceneDistance + slack)
    {
        discard;
    }
#ifdef POINTS
    // A point drawn wider than its material draws it also lies in front of
    // the pixels around it, which hold what is behind it.
    if (fragmentDistance < sceneDistance - slack)
    {
        discard;
    }
#endif

    float2 currentUv = ndc_to_uv(input.currentClip.xy / input.currentClip.w);
    float2 previousUv = ndc_to_uv(input.previousClip.xy / input.previousClip.w);
    return currentUv - previousUv;
}
