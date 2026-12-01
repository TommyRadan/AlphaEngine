// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// Instanced unlit geometry: the material tint times the per-instance
// colour. The model matrix and colour arrive as ordinary vertex attributes
// from a per-instance stream (stepped once per instance) rather than being
// indexed by the instance index. Location 0 is the shared geometry
// position; the model matrix occupies four consecutive float4 slots (one
// per column) and the tint follows.

#include "include/bindings.hlsli"
#include "include/per_frame.hlsli"

struct vertex_input
{
    [[vk::location(0)]] float3 position : POSITION;
    [[vk::location(1)]] float4 model0 : MODEL0;
    [[vk::location(2)]] float4 model1 : MODEL1;
    [[vk::location(3)]] float4 model2 : MODEL2;
    [[vk::location(4)]] float4 model3 : MODEL3;
    [[vk::location(5)]] float4 instanceTint : COLOR0;
};

struct vertex_output
{
    // The depth pre-pass runs this same stage in a depth-only pipeline and
    // the scene pass then compares against the depth it wrote, so the clip
    // position must come out bit-identical in both pipelines.
    precise float4 position : SV_Position;
    [[vk::location(0)]] float4 instanceColor : COLOR0;
};

// A constant buffer: a single float4 tint, 16 bytes.
struct Material
{
    float4 color;
};

[[vk::binding(BINDING_MATERIAL_PARAMS, 2)]] ConstantBuffer<Material> u_material;

vertex_output vs_main(vertex_input input)
{
    vertex_output output;
    // The four attributes are the matrix's columns.
    float4x4 model = transpose(float4x4(input.model0, input.model1, input.model2, input.model3));
    output.instanceColor = input.instanceTint;
    output.position = mul(mul(u_frame.viewProjectionMatrix, model), float4(input.position, 1.0));
    return output;
}

float4 ps_main(vertex_output input) : SV_Target0
{
    return u_material.color * input.instanceColor;
}
