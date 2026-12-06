// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// What the shadow-caster stages of the shader generated from a material
// graph are built on: include/material_graph.hlsli includes it in place of
// the lit vertex stage and lighting when the shader is compiled with
// AE_SHADOW_CASTER, as the shadow passes compile an alpha-tested graph's
// caster (rendering_engine/passes/shadow_casters.hpp). The vertex stage
// places the caster through the light's view-projection from its record in
// the draw-data buffer (group 1), as passes/shadow.hlsl does, and hands the
// fragment stage what a graph reads of its fragment under the names the
// lit vertex stage gives them: the world position and normal, the texture
// coordinate and the camera's position, which the light block carries
// (include/shadow_light.hlsli) with the clock, so a graph's opacity reads
// in the shadow map as in the image. The instance's own per-material
// group is bound at group 2, as in the scene pass.
//
// A caster has no tangent frame, skinning or per-instance stream: its
// variants are compiled without HAS_TANGENTS, SKINNED and INSTANCED
// (rendering_engine::material_template::shadow_caster_keywords), and its
// vertex stream is the position, texture coordinate and normal every
// record a graph draws starts with.
#ifndef AE_MATERIAL_GRAPH_CASTER_HLSLI
#define AE_MATERIAL_GRAPH_CASTER_HLSLI

#include "include/per_draw.hlsli"
#include "include/shadow_light.hlsli"

struct vertex_input
{
    [[vk::location(0)]] float3 position : POSITION;
    [[vk::location(1)]] float2 uv : TEXCOORD0;
    [[vk::location(2)]] float3 normal : NORMAL;
    uint instance : SV_InstanceID;
};

struct vertex_output
{
    float4 position : SV_Position;
    [[vk::location(0)]] float3 worldPosition : WORLD_POSITION;
    [[vk::location(1)]] float3 worldNormal : WORLD_NORMAL;
    [[vk::location(2)]] float2 texCoord : TEXCOORD0;
    [[vk::location(3)]] float3 cameraPosition : CAMERA_POSITION;
};

// The caster's vertex stage, which its vs_main returns.
vertex_output caster_vertex(vertex_input input)
{
    DrawData draw = draw_record(input.instance);
    float4 world = mul(draw.modelMatrix, float4(input.position, 1.0));
    vertex_output output;
    output.worldPosition = world.xyz;
    output.worldNormal = mul((float3x3)draw.normalMatrix, input.normal);
    output.texCoord = input.uv;
    output.cameraPosition = u_light.cameraPosition.xyz;
    output.position = mul(u_light.lightViewProj, world);
    return output;
}

#endif // AE_MATERIAL_GRAPH_CASTER_HLSLI
