// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// The vertex stage of the lit surfaces, the standard material
// (materials/standard.hlsl) and the material graphs
// (include/material_graph.hlsli), which run the same lighting
// (include/lit_shading.hlsli) over what it hands the fragment stage: the
// world position, normal and tangent frame, the texture coordinate, the
// camera position and the draw's baked lighting coordinate
// (include/baked_lighting.hlsli). The keywords it reads:
//   HAS_TANGENTS          the tangent (location 3) rides the model matrix
//                         to the fragment stage, for normal mapping
//   SKINNED               the joint indices (location 4) and weights (5)
//                         of the skinned record move the vertex by the
//                         draw's joint palette (include/per_draw.hlsli)
//                         before the model matrix
//   INSTANCED             each instance's model matrix (locations 6-9) and
//                         tint (10) come from the per-instance stream and
//                         place the vertex instead of the draw's
//   USE_VOLUME            the length of each axis of the model matrix is
//                         handed to the fragment stage, which scales the
//                         volume's thickness by it
//   AE_MATERIAL_BY_INDEX  the draw's material slot is handed to the
//                         fragment stage, which reads its material's record
//                         at it
#ifndef AE_LIT_VERTEX_HLSLI
#define AE_LIT_VERTEX_HLSLI

#include "include/bindings.hlsli"
#include "include/per_frame.hlsli"
#include "include/per_draw.hlsli"
#include "include/baked_lighting.hlsli"

struct vertex_input
{
    [[vk::location(0)]] float3 position : POSITION;
    [[vk::location(1)]] float2 uv : TEXCOORD0;
    [[vk::location(2)]] float3 normal : NORMAL;
#ifdef HAS_TANGENTS
    [[vk::location(3)]] float4 tangent : TANGENT;
#endif
#ifdef SKINNED
    [[vk::location(4)]] uint4 joints : BLENDINDICES;
    [[vk::location(5)]] float4 weights : BLENDWEIGHT;
#endif
#ifdef INSTANCED
    // The per-instance record (mesh_instance): the instance's model matrix,
    // a column per attribute, and its tint.
    [[vk::location(6)]] float4 instanceModel0 : INSTANCE_MODEL0;
    [[vk::location(7)]] float4 instanceModel1 : INSTANCE_MODEL1;
    [[vk::location(8)]] float4 instanceModel2 : INSTANCE_MODEL2;
    [[vk::location(9)]] float4 instanceModel3 : INSTANCE_MODEL3;
    [[vk::location(10)]] float4 instanceTint : INSTANCE_TINT;
#endif
    uint instance : SV_InstanceID;
    BAKED_LIGHTING_VERTEX_INPUT
};

struct vertex_output
{
    // The depth pre-pass runs this same stage in a depth-only pipeline and
    // the scene pass then compares against the depth it wrote, so the clip
    // position must come out bit-identical in both pipelines.
    precise float4 position : SV_Position;
    [[vk::location(0)]] float3 worldPosition : WORLD_POSITION;
    [[vk::location(1)]] float3 worldNormal : WORLD_NORMAL;
    [[vk::location(2)]] float2 texCoord : TEXCOORD0;
    [[vk::location(3)]] float3 cameraPosition : CAMERA_POSITION;
#ifdef HAS_TANGENTS
    [[vk::location(4)]] float4 worldTangent : WORLD_TANGENT;
#endif
#ifdef INSTANCED
    // The instance's tint, which multiplies the base colour.
    [[vk::location(5)]] nointerpolation float4 tint : INSTANCE_TINT;
#endif
#ifdef USE_VOLUME
    // The length of each axis of the draw's model matrix, which scales the
    // volume's thickness, given in the mesh's units, into world units
    // (include/transmission.hlsli).
    [[vk::location(6)]] nointerpolation float3 modelScale : MODEL_SCALE;
#endif
#ifdef AE_MATERIAL_BY_INDEX
    // The draw's material slot, which the fragment stage has no instance
    // index to find itself; the member include/per_material.hlsli's
    // ae_material_fragment reads.
    [[vk::location(BINDING_MATERIAL_SLOT_LOCATION)]] nointerpolation uint ae_material_slot_varying : AE_MATERIAL_SLOT;
#endif
    BAKED_LIGHTING_VARYING
};

#ifdef INSTANCED
// The inverse-transpose of m: its columns are the cross products of the
// pairs of m's columns over its determinant.
float3x3 inverse_transpose(float3x3 m)
{
    float3x3 columns = transpose(m);
    float3 c0 = columns[0];
    float3 c1 = columns[1];
    float3 c2 = columns[2];
    float3 r0 = cross(c1, c2);
    float determinant = dot(c0, r0);
    return transpose(float3x3(r0, cross(c2, c0), cross(c0, c1))) / determinant;
}
#endif

// The vertex stage's whole work, which a lit surface's vs_main returns.
vertex_output lit_vertex(vertex_input input)
{
#ifdef INSTANCED
    // An instanced draw is a direct draw whose instance index counts its
    // instances, so it reads its record at the pushed index alone.
    DrawData draw = draw_record_pushed();
#else
    DrawData draw = draw_record(input.instance);
#endif
    vertex_output output;
#ifdef SKINNED
    // The palette maps the bind pose into the mesh node's space, so the
    // skinned vertex then rides the model matrix like any other. Joints
    // are rigid (rotation, translation, uniform scale), so the skin's 3x3
    // carries the normal and tangent directions; the fragment stage
    // renormalises them.
    float4x4 skin = skin_matrix(draw, input.joints, input.weights);
    float4 localPosition = mul(skin, float4(input.position, 1.0));
    float3 localNormal = mul((float3x3)skin, input.normal);
#else
    float4 localPosition = float4(input.position, 1.0);
    float3 localNormal = input.normal;
#endif

#ifdef INSTANCED
    // The instance's own placement stands in for the draw's: its normal
    // matrix, the inverse-transpose of its 3x3, is worked out per vertex,
    // as no per-instance record holds one.
    float4x4 modelMatrix =
        transpose(float4x4(input.instanceModel0, input.instanceModel1, input.instanceModel2, input.instanceModel3));
    float3x3 normalMatrix = inverse_transpose((float3x3)modelMatrix);
    output.tint = input.instanceTint;
#else
    float4x4 modelMatrix = draw.modelMatrix;
    // The per-draw normal matrix is the inverse-transpose of the
    // model's 3x3, so non-uniform scale does not skew the normal.
    float3x3 normalMatrix = (float3x3)draw.normalMatrix;
#endif
    float4 world = mul(modelMatrix, localPosition);
    output.worldPosition = world.xyz;
#ifdef USE_VOLUME
    // A row of the transpose is a column of the matrix, an axis.
    float3x3 axes = transpose((float3x3)modelMatrix);
    output.modelScale = float3(length(axes[0]), length(axes[1]), length(axes[2]));
#endif
    output.worldNormal = mul(normalMatrix, localNormal);
#ifdef HAS_TANGENTS
    // The tangent is a direction along the surface, so it rides
    // the model matrix directly; the handedness sign passes
    // through in .w to rebuild the bitangent.
#ifdef SKINNED
    float3 localTangent = mul((float3x3)skin, input.tangent.xyz);
#else
    float3 localTangent = input.tangent.xyz;
#endif
    output.worldTangent = float4(mul((float3x3)modelMatrix, localTangent), input.tangent.w);
#endif
    output.texCoord = input.uv;
    output.cameraPosition = u_frame.cameraPosition.xyz;
    output.position = mul(u_frame.viewProjectionMatrix, world);
#ifdef AE_MATERIAL_BY_INDEX
    output.ae_material_slot_varying = draw_material_slot(draw);
#endif
    baked_lighting_vertex(draw, input, output);
    return output;
}

// The world-space normal a tangent-space normal tangentNormal (in [-1, 1])
// stands for, about the unit surface normal N and the interpolated tangent
// frame worldTangent (the tangent in xyz, the bitangent's handedness in w).
float3 perturb_normal(float3 N, float4 worldTangent, float3 tangentNormal)
{
    // Gram-Schmidt re-orthonormalize the interpolated tangent
    // against the normal, then rebuild the bitangent with the
    // stored handedness.
    float3 T = normalize(worldTangent.xyz - N * dot(N, worldTangent.xyz));
    float3 B = cross(N, T) * worldTangent.w;
    return normalize(mul(tangentNormal, float3x3(T, B, N)));
}

#endif // AE_LIT_VERTEX_HLSLI
