// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// Depth-only stage for instanced casters, shared by the directional shadow
// pass and each tile of the local-light shadow atlas. The instanced twin
// of shadow.hlsl: the model matrix arrives as four float4 attributes, its
// columns, from the per-instance stream instanced_mesh binds at vertex
// slot 1 (the same record materials/instanced.hlsl reads; the tint that
// follows the matrix is not declared here), so there is no per-draw block.

struct vertex_input
{
    [[vk::location(0)]] float3 position : POSITION;
    [[vk::location(1)]] float4 model0 : MODEL0;
    [[vk::location(2)]] float4 model1 : MODEL1;
    [[vk::location(3)]] float4 model2 : MODEL2;
    [[vk::location(4)]] float4 model3 : MODEL3;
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
    float4x4 model = transpose(float4x4(input.model0, input.model1, input.model2, input.model3));
    return mul(mul(u_light.lightViewProj, model), float4(input.position, 1.0));
}
