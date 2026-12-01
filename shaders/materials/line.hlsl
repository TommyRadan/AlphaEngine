// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// Unlit line list: the material colour times the per-vertex colour.

#include "include/bindings.hlsli"
#include "include/per_frame.hlsli"
#include "include/per_draw.hlsli"

struct vertex_input
{
    [[vk::location(0)]] float3 position : POSITION;
    [[vk::location(1)]] float3 color : COLOR0;
    uint instance : SV_InstanceID;
};

struct vertex_output
{
    // The depth pre-pass runs this same stage in a depth-only pipeline and
    // the scene pass then compares against the depth it wrote, so the clip
    // position must come out bit-identical in both pipelines.
    precise float4 position : SV_Position;
    [[vk::location(0)]] float3 lineColor : COLOR0;
};

// A constant buffer: a single float4 color, 16 bytes.
struct Material
{
    float4 color;
};

[[vk::binding(BINDING_MATERIAL_PARAMS, 2)]] ConstantBuffer<Material> u_material;

vertex_output vs_main(vertex_input input)
{
    DrawData draw = draw_record(input.instance);
    vertex_output output;
    output.lineColor = input.color;
    float4x4 MVP = mul(u_frame.viewProjectionMatrix, draw.modelMatrix);
    output.position = mul(MVP, float4(input.position, 1.0));
    return output;
}

float4 ps_main(vertex_output input) : SV_Target0
{
    return u_material.color * float4(input.lineColor, 1.0);
}
