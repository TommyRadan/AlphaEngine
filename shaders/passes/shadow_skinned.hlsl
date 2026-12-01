// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// Depth-only stage for skinned casters, shared by the directional shadow
// pass and each tile of the local-light shadow atlas. The skinned twin of
// shadow.hlsl: the vertex is moved by the caster's joint palette in the
// draw-data group (group 1) exactly as the standard material's SKINNED
// variant moves it (include/per_draw.hlsli), then placed by its model
// matrix, so the shadow matches the drawn pose.

#define SKINNED
#include "include/per_draw.hlsli"

// The skinned record's position, joint indices and weights, at the
// locations the standard material's skinning variant reads them.
struct vertex_input
{
    [[vk::location(0)]] float3 position : POSITION;
    [[vk::location(4)]] uint4 joints : BLENDINDICES;
    [[vk::location(5)]] float4 weights : BLENDWEIGHT;
    uint instance : SV_InstanceID;
};

// Pass-private: the light's view-projection at binding 0 of group 0, as in
// shadow.hlsl.
struct LightFrame
{
    float4x4 lightViewProj;
};

[[vk::binding(0, 0)]] ConstantBuffer<LightFrame> u_light;

float4 vs_main(vertex_input input) : SV_Position
{
    DrawData draw = draw_record(input.instance);
    float4 localPosition = mul(skin_matrix(draw, input.joints, input.weights), float4(input.position, 1.0));
    return mul(mul(u_light.lightViewProj, draw.modelMatrix), localPosition);
}
