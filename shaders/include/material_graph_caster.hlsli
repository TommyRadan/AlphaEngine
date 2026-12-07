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
// A caster has no tangent frame or skinning: its variants are compiled
// without HAS_TANGENTS and SKINNED
// (rendering_engine::material_template::shadow_caster_keywords), and its
// vertex stream is the position, texture coordinate and normal every
// record a graph draws starts with. An instanced caster (INSTANCED) is
// placed by its instance's record, from the per-instance stream at
// locations 6 to 9 (include/instance_matrix.hlsli), instead of the draw
// record. A material that moves its vertices (AE_VERTEX_DISPLACEMENT, see
// include/lit_vertex.hlsli) moves the caster's alike, for the camera the
// view renders with, so its shadow moves with it.
#ifndef AE_MATERIAL_GRAPH_CASTER_HLSLI
#define AE_MATERIAL_GRAPH_CASTER_HLSLI

#include "include/per_draw.hlsli"
#include "include/shadow_light.hlsli"
#include "include/translucent_shadow.hlsli"

struct vertex_input
{
    [[vk::location(0)]] float3 position : POSITION;
    [[vk::location(1)]] float2 uv : TEXCOORD0;
    [[vk::location(2)]] float3 normal : NORMAL;
#ifdef INSTANCED
    [[vk::location(6)]] float4 instanceModel0 : INSTANCE_MODEL0;
    [[vk::location(7)]] float4 instanceModel1 : INSTANCE_MODEL1;
    [[vk::location(8)]] float4 instanceModel2 : INSTANCE_MODEL2;
    [[vk::location(9)]] float4 instanceModel3 : INSTANCE_MODEL3;
#endif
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

#ifdef INSTANCED
#include "include/instance_matrix.hlsli"
#endif

#ifdef AE_VERTEX_DISPLACEMENT
// The material's displacement, as include/lit_vertex.hlsli declares it.
void displace_vertex(inout float3 world_position,
                     inout float3 world_normal,
                     float3 local_position,
                     float4x4 model_matrix,
                     float3 camera_position);
#endif

// The caster's vertex stage, which its vs_main returns.
vertex_output caster_vertex(vertex_input input)
{
#ifdef INSTANCED
    float4x4 modelMatrix =
        instance_model_matrix(input.instanceModel0, input.instanceModel1, input.instanceModel2, input.instanceModel3);
    float3x3 normalMatrix = inverse_transpose((float3x3)modelMatrix);
#else
    DrawData draw = draw_record(input.instance);
    float4x4 modelMatrix = draw.modelMatrix;
    float3x3 normalMatrix = (float3x3)draw.normalMatrix;
#endif
    float4 world = mul(modelMatrix, float4(input.position, 1.0));
    float3 worldNormal = mul(normalMatrix, input.normal);
#ifdef AE_VERTEX_DISPLACEMENT
    displace_vertex(world.xyz, worldNormal, input.position, modelMatrix, u_light.cameraPosition.xyz);
#endif
    vertex_output output;
    output.worldPosition = world.xyz;
    output.worldNormal = worldNormal;
    output.texCoord = input.uv;
    output.cameraPosition = u_light.cameraPosition.xyz;
    output.position = mul(u_light.lightViewProj, world);
    return output;
}

#endif // AE_MATERIAL_GRAPH_CASTER_HLSLI
